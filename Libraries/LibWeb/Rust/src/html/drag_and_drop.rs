/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! What the drag-and-drop processing model asks of the nodes it drags and drops onto, see
//! Bindings/Rust/src/html/drag_and_drop.rs. https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model

use core::ptr::NonNull;

use libwebcommon_rust::infra::strings::normalize_newlines;

use crate::css::css_pixels::{CssPixelPoint, CssPixelRect, CssPixels};
use crate::dom::cssom_view::{document_element, range_get_client_rects, viewport_rect};
use crate::dom::editability;
use crate::dom::hooks;
use crate::dom::node::NodeCell;
use crate::dom::node_class::NodeClassId;
use crate::dom::node_ref::NodeRef;
use crate::dom::queries::flat_tree_parent;
use crate::dom::range::{RangeCell, RangeException, RelativeBoundaryPointPosition};
use crate::dom::range::{is_point_in_range, position_of_boundary_point, range_boundary_points, range_common_ancestor};
use crate::editing::clipboard::{selected_html, selected_text};
use crate::editing::exec_command;
use crate::html::focus::run_focusing_steps_for;
use crate::html::html_element::draggable;
use crate::html::input_state::{INPUT_FACT_HAS_SELECTABLE_TEXT, facts, type_state};
use crate::html::key_input::{
    EventResult, InputData, InputEventsTarget, InputEventsTargetKind, InputType, active_input_events_target,
    active_input_events_target_of, fire_beforeinput_event_for, fully_active_document_of, is_active_document_of,
};
use crate::html::mouse_selection::caret_boundary_at_point;
use crate::html::presentational_hints::{attribute, attribute_in_no_namespace};
use crate::html::text_control::{SELECTION_DIRECTION_NONE, SelectionSource, is_text_control, set_the_selection_range};
use crate::html::text_control::{text_control_core, text_node};
use crate::selection::core::get_selection;
use crate::stage::MainThread;
use crate::stage::MayRunScript;
use crate::stage::OnMainThread;

pub use crate::html::key_input::EventHandlerRef;

/// The first element, going up the ancestor chain, starting at `node`, that has the IDL attribute draggable set to true.
/// https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model
pub(crate) fn first_draggable_inclusive_ancestor(main_thread: &MainThread<'_>, node: NodeRef) -> Option<NodeRef> {
    // AD-HOC: HTML says to follow the ancestor chain. Use the flat tree so a handle can drag an element outside
    // its shadow root or one that contains its slot. See https://github.com/whatwg/html/issues/10185.
    core::iter::successors(Some(node), |node| flat_tree_parent(*node))
        .find(|&node| node.class_id().is_a(NodeClassId::HTMLElement) && draggable(main_thread, node))
}

/// See first_draggable_inclusive_ancestor().
pub fn draggable_inclusive_ancestor(cx: impl OnMainThread, node: &NodeCell) -> Option<NodeRef> {
    let (main_thread, this) = crate::dom::bindings::main_thread_and_node(cx, node);
    first_draggable_inclusive_ancestor(&main_thread, this)
}

/// Step 7.2 of the drag-and-drop processing model for one of the dragged nodes: the URLs it adds to urls.
/// https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model
pub fn urls_of_dragged_node(cx: impl OnMainThread, node: &NodeCell) -> Vec<ak::Utf16String> {
    let (main_thread, node) = crate::dom::bindings::main_thread_and_node(cx, node);
    let class_id = node.class_id();
    let url_attribute = if class_id.is_a(NodeClassId::HTMLAnchorElement) {
        // If the node is an a element with an href attribute
        //     Add to urls the result of encoding-parsing-and-serializing a URL given the element's href content
        //     attribute's value, relative to the element's node document.
        ak::fly_string_raw!("href")
    } else if class_id.is_a(NodeClassId::HTMLImageElement) {
        // If the node is an img element with a src attribute
        //     Add to urls the result of encoding-parsing-and-serializing a URL given the element's src content
        //     attribute's value, relative to the element's node document.
        ak::fly_string_raw!("src")
    } else {
        return Vec::new();
    };
    let Some(element) = node.read(&main_thread).as_element() else {
        return Vec::new();
    };
    // NB: Whether the element has the attribute goes by its qualified name, while the value read is that of the
    //     attribute in no namespace, or the empty string if there is none.
    if attribute(element, url_attribute).is_none() {
        return Vec::new();
    }
    let value = attribute_in_no_namespace(element, url_attribute)
        .map_or(ak::Utf16StringUnits::Ascii(&[]), |value| value.units());
    node.document_object()
        .encoding_parse_and_serialize_url(value)
        .into_iter()
        .collect()
}

/// Whether `node`, or the text control whose UA shadow tree holds it, is a text control that can be edited, or an editing
/// host or editable element, which a drag of text can drop into.
/// https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model
pub fn is_text_drop_target(cx: impl OnMainThread, node: &NodeCell) -> bool {
    let (main_thread, node) = crate::dom::bindings::main_thread_and_node(cx, node);
    // NB: A drop on the text of a text control lands on a node in the control's UA shadow tree.
    let root = node.root();
    let node = if root.is_user_agent_internal_shadow_root() {
        let Some(host) = root.host() else {
            return false;
        };
        host
    } else {
        node
    };
    // AD-HOC: Like other browsers, every input that can have a text editing cursor takes dropped text, not only those
    //         in the Text state, and read-only or disabled controls take none.
    let class_id = node.class_id();
    if class_id.is_a(NodeClassId::HTMLTextAreaElement) {
        return exec_command::is_mutable(&main_thread, node);
    }
    if class_id.is_a(NodeClassId::HTMLInputElement) {
        return facts(type_state(node)) & INPUT_FACT_HAS_SELECTABLE_TEXT != 0
            && exec_command::is_mutable(&main_thread, node);
    }
    editability::is_editable_or_editing_host(&main_thread, node)
}

/// `node` if it is an element, or else its first ancestor that is one.
pub fn inclusive_ancestor_element(cx: impl OnMainThread, node: &NodeCell) -> Option<NodeRef> {
    let (_, this) = crate::dom::bindings::main_thread_and_node(cx, node);
    core::iter::successors(Some(this), |node| node.parent()).find(|node| node.is_element())
}

/// Where a selection that the user drags is, which the drag-and-drop operation keeps so that a drop can tell whether it
/// lands on the selection, and so that a drop that moves the selection can delete it.
#[derive(Clone, Copy)]
pub enum DraggedSelectionPlace<'a> {
    /// The selection of a text control, between the offsets in its value.
    TextControl {
        text_control: &'a NodeCell,
        start: u32,
        end: u32,
    },
    /// The selection in the document, as a live range of the operation's, which follows changes to the document.
    Range(&'a RangeCell),
}

/// A selection that the user drags, which is dragged instead of any draggable element.
#[derive(Clone, Copy)]
pub struct DraggedSelection<'a> {
    /// Where the selection is, if it is anywhere that a drop could delete it from.
    pub place: Option<DraggedSelectionPlace<'a>>,
    /// Whether the selection can be edited, so that a drop that moves it deletes it.
    pub is_editable: bool,
}

/// A selection that a press inside it starts dragging.
pub struct SelectionToDrag {
    /// https://html.spec.whatwg.org/multipage/dnd.html#source-node
    /// The Text node that the user started the drag on.
    pub source_node: NodeRef,
    /// The text of the selection, which is not empty.
    pub text: ak::Utf16String,
    /// The markup of the selection, if it has any.
    pub html: Option<ak::Utf16String>,
    /// Where the selection is, if it is anywhere that a drop could delete it from.
    pub place: Option<Place>,
    /// Whether the selection can be edited, so that a drop that moves it deletes it.
    pub is_editable: bool,
}

/// DraggedSelectionPlace, as the steps below hold it, and as selection_to_drag() answers it.
#[derive(Clone, Copy)]
pub enum Place {
    TextControl {
        text_control: NodeRef,
        start: u32,
        end: u32,
    },
    Range(NonNull<RangeCell>),
}

impl Place {
    fn of(cx: impl OnMainThread, place: DraggedSelectionPlace<'_>) -> Self {
        match place {
            DraggedSelectionPlace::TextControl {
                text_control,
                start,
                end,
            } => Self::TextControl {
                text_control: crate::dom::bindings::node(cx, text_control),
                start,
                end,
            },
            DraggedSelectionPlace::Range(range) => Self::Range(NonNull::from(range)),
        }
    }
}

/// The text control whose UA shadow tree holds `node`, if any.
fn text_control_containing(node: NodeRef) -> Option<NodeRef> {
    let root = node.root();
    if !root.is_user_agent_internal_shadow_root() {
        return None;
    }
    root.host().filter(is_text_control)
}

/// The editing host that text dropped at a point in `node` goes into, if any.
fn editing_host_of_drop_point(main_thread: &MainThread<'_>, node: NodeRef) -> Option<NodeRef> {
    if editability::is_editing_host(main_thread, node) {
        return Some(node);
    }
    if !editability::is_editable(main_thread, node) {
        return None;
    }
    editability::editing_host(main_thread, node).filter(|&host| editability::is_editing_host(main_thread, host))
}

/// The length of the data of the Text node `text`.
fn text_length(main_thread: &MainThread<'_>, text: NodeRef) -> u32 {
    text.read(main_thread).data().units().len() as u32
}

fn text_descendants(root: NodeRef) -> impl Iterator<Item = NodeRef> {
    root.inclusive_descendants()
        .filter(|node| node.class_id().is_a(NodeClassId::Text))
}

/// How many characters of text in `root` come before `point`, a boundary point in it, as the stringification of a range
/// from the start of `root` to `point` counts them.
fn text_length_before(main_thread: &MainThread<'_>, root: NodeRef, point: (NodeRef, u32)) -> u32 {
    let mut length = 0;
    for text in text_descendants(root) {
        if text == point.0 {
            return length + point.1;
        }
        let position = position_of_boundary_point((text.read(main_thread), 0), (point.0.read(main_thread), point.1));
        if position != RelativeBoundaryPointPosition::Before {
            break;
        }
        length += text_length(main_thread, text);
    }
    length
}

/// The boundary point that `length` characters of text in `root` come before. Unlike a live range, this finds the same
/// point again after editing replaces the Text nodes there.
fn boundary_point_after_text_length(
    main_thread: &MainThread<'_>,
    root: NodeRef,
    length: u32,
) -> Option<(NodeRef, u32)> {
    let mut length_so_far = 0;
    for text in text_descendants(root) {
        let length_of_text = text_length(main_thread, text);
        if length_so_far + length_of_text >= length {
            return Some((text, length - length_so_far));
        }
        length_so_far += length_of_text;
    }
    None
}

fn is_within_dragged_selection(
    main_thread: &MainThread<'_>,
    place: Place,
    drop_node: NodeRef,
    drop_offset: u32,
) -> bool {
    match place {
        Place::TextControl {
            text_control,
            start,
            end,
        } => text_control_containing(drop_node) == Some(text_control) && drop_offset >= start && drop_offset <= end,
        Place::Range(range) => {
            // SAFETY: The operation keeps its range alive.
            let range = unsafe { range.as_ref() };
            let is_within = is_point_in_range(main_thread, range.core(), drop_node.read(main_thread), drop_offset);
            is_within.exception == RangeException::None && is_within.value != 0
        }
    }
}

/// The selection that a press at `press_position` in the visual viewport of `document` starts dragging, if the press is
/// over a node and the selection has text. Updates the layout.
///
/// # Safety
///
/// The range of a selection in the document, a new live range, is only guaranteed to stay alive while the conservative
/// scan sees it, so the caller must root it before it next allocates.
pub unsafe fn selection_to_drag(
    cx: impl OnMainThread,
    document: &NodeCell,
    press_position: CssPixelPoint,
) -> Option<SelectionToDrag> {
    let (mut main_thread, document_ref) = crate::dom::bindings::may_run_script_and_node(cx, document);

    // NB: The selected text of a password field is empty, so it is never dragged.
    let text = selected_text(&mut main_thread, document_ref);
    if text.is_empty() {
        return None;
    }
    let html = Some(selected_html(&mut main_thread, document_ref)).filter(|html| !html.is_empty());

    // NB: The node under the press is the Text node that the user started the drag on, which is inside the UA shadow tree
    //     of a text control.
    let (source_node, _) = caret_boundary_at_point(&mut main_thread, document_ref, press_position)?;

    // NB: Remember where the dragged selection is, so that moving it can delete it.
    // NB: The input events target of editable content is the document, which stands for its active editing host, not
    //     a node.
    let (place, is_editable) = match active_input_events_target(&main_thread, document_ref, Some(source_node)) {
        Some(InputEventsTarget {
            kind: InputEventsTargetKind::TextControl,
            node: text_control,
        }) => {
            let core = text_control_core(&text_control);
            let place = Place::TextControl {
                text_control,
                start: core.selection_start(),
                end: core.selection_end(),
            };
            (Some(place), exec_command::is_mutable(&main_thread, text_control))
        }
        _ => match get_selection(document_ref).and_then(|selection| selection.points(&main_thread)) {
            Some((start, end)) => {
                // NB: The range lives on the stack, where the conservative scan finds it.
                let range = hooks::create_range(&mut main_thread, start.0, start.1, end.0, end.1);
                let editing_host = editability::editing_host(&main_thread, start.0);
                let is_editable =
                    editing_host.is_some() && editing_host == editability::editing_host(&main_thread, end.0);
                (Some(Place::Range(range)), is_editable)
            }
            None => (None, false),
        },
    };

    Some(SelectionToDrag {
        source_node,
        text,
        html,
        place,
        is_editable,
    })
}

/// The element that the rendering of the selected content of `selection` is taken from for its default feedback, which is
/// the one that contains it, or the text control whose selection it is, and the part of the viewport that the selected
/// content covers. None if none of it is in the viewport.
/// https://html.spec.whatwg.org/multipage/dnd.html#drag-data-store-default-feedback
///
/// # Safety
///
/// The cells of the selection must be live.
pub unsafe fn selection_feedback_source(
    cx: impl OnMainThread,
    selection: DraggedSelection<'_>,
) -> Option<(NodeRef, CssPixelRect)> {
    let mut main_thread = crate::dom::bindings::may_run_script(cx);
    let (element, range) = match Place::of(cx, selection.place?) {
        Place::TextControl {
            text_control,
            start,
            end,
        } => {
            let text = text_node(&text_control)?;
            let length = text_length(&main_thread, text);
            let range = hooks::create_range(&mut main_thread, text, start.min(length), text, end.min(length));
            (text_control, range)
        }
        Place::Range(range) => {
            // SAFETY: The caller keeps the range alive.
            let ancestor = NodeRef::from(range_common_ancestor(&main_thread, unsafe { range.as_ref() }));
            let element = if ancestor.is_element() {
                Some(ancestor)
            } else if ancestor.class_id().is_a(NodeClassId::Document) {
                document_element(ancestor)
            } else {
                // NB: The parent of a Text node, or else the host of the shadow root that is its parent.
                ancestor.parent().and_then(|parent| {
                    if parent.is_element() {
                        Some(parent)
                    } else {
                        parent.host()
                    }
                })
            };
            (element?, range)
        }
    };

    // NB: The range is on the stack, where the conservative scan finds it.
    // SAFETY: The range is live, as above.
    let client_rects = range_get_client_rects(cx, unsafe { range.as_ref() });
    let viewport_size = viewport_rect(element.document()).size();
    let viewport = CssPixelRect::new(
        CssPixels::default(),
        CssPixels::default(),
        viewport_size.width,
        viewport_size.height,
    );
    let covered = client_rects
        .into_iter()
        .map(|rect| {
            CssPixelRect::new(
                CssPixels::nearest_value_for(rect.x),
                CssPixels::nearest_value_for(rect.y),
                CssPixels::nearest_value_for(rect.width),
                CssPixels::nearest_value_for(rect.height),
            )
            .intersected(viewport)
        })
        .filter(|rect| !rect.is_empty())
        .reduce(|covered, rect| {
            let (x, y) = (covered.x.min(rect.x), covered.y.min(rect.y));
            let (right, bottom) = (covered.right().max(rect.right()), covered.bottom().max(rect.bottom()));
            CssPixelRect::new(x, y, right - x, bottom - y)
        })?;
    Some((element, covered))
}

// https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model:event-dnd-dragend
// Delete the dragged selection from the relevant text control or editing host, as a move does.
fn delete_dragged_selection(
    main_thread: &mut MayRunScript<'_>,
    handler: EventHandlerRef,
    document: NodeRef,
    place: Place,
) {
    let focus_target = match place {
        Place::TextControl { text_control, .. } => Some(text_control),
        Place::Range(range) => {
            // SAFETY: The operation keeps its range alive.
            let (start, end) = range_boundary_points(main_thread, unsafe { range.as_ref() });
            let (start, end) = ((NodeRef::from(start.0), start.1), (NodeRef::from(end.0), end.1));
            (start != end)
                .then(|| editability::editing_host(main_thread, start.0))
                .flatten()
        }
    };
    let Some(focus_target) = focus_target.filter(|node| node.is_connected()) else {
        return;
    };

    run_focusing_steps_for(main_thread, focus_target);
    if !is_active_document_of(main_thread, handler, document) {
        return;
    }

    match place {
        Place::TextControl { start, end, .. } => set_the_selection_range(
            main_thread,
            focus_target,
            Some(start),
            Some(end),
            SELECTION_DIRECTION_NONE,
            SelectionSource::Ui,
        ),
        Place::Range(range) => {
            let Some(selection) = get_selection(document) else {
                return;
            };
            // SAFETY: The operation keeps its range alive.
            let (start, end) = range_boundary_points(main_thread, unsafe { range.as_ref() });
            let (start, end) = ((NodeRef::from(start.0), start.1), (NodeRef::from(end.0), end.1));
            if selection.set_base_and_extent(main_thread, start, end).is_err() {
                return;
            }
        }
    }

    if fire_beforeinput_event_for(main_thread, handler, InputType::DeleteByDrag, InputData::none())
        == EventResult::Cancelled
    {
        return;
    }
    if !is_active_document_of(main_thread, handler, document) {
        return;
    }
    if let Some(target) = active_input_events_target_of(main_thread, handler) {
        target.delete(main_thread, InputType::DeleteByDrag);
    }
}

/// https://html.spec.whatwg.org/multipage/dnd.html#drag-and-drop-processing-model:event-dnd-drop
/// Part of the default action of a drop on a text control, editing host, or editable element: inserts `text`, and its
/// markup `html` where it has any, at the drop point `drop_position` in the visual viewport of the active document of
/// the navigable of `handler`, in a manner consistent with platform-specific conventions, first deleting
/// `dragged_selection` if the drop moves it. Answers whether the text was inserted.
///
/// # Safety
///
/// The cells of the dragged selection must be live. Runs script.
#[allow(clippy::too_many_arguments)]
pub unsafe fn insert_dropped_text(
    cx: impl OnMainThread,
    handler: EventHandlerRef,
    drop_position: CssPixelPoint,
    text: &ak::Utf16String,
    html: Option<&ak::Utf16String>,
    dragged_selection: Option<DraggedSelection<'_>>,
    is_move: bool,
) -> bool {
    let mut main_thread = crate::dom::bindings::may_run_script(cx);
    let main_thread = &mut main_thread;
    let dragged_place = dragged_selection
        .and_then(|selection| selection.place)
        .map(|place| Place::of(cx, place));

    // NB: The drop event's listeners may have disturbed the world.
    let Some(document) = fully_active_document_of(main_thread, handler) else {
        return false;
    };

    let Some((mut drop_node, mut drop_offset)) = caret_boundary_at_point(main_thread, document, drop_position) else {
        return false;
    };

    // INTEROP: Dropping a selection onto itself changes nothing in Blink, WebKit, or Gecko.
    if dragged_place.is_some_and(|place| is_within_dragged_selection(main_thread, place, drop_node, drop_offset)) {
        return false;
    }

    let drop_text_control = text_control_containing(drop_node);

    // INTEROP: Blink and Gecko delete a moved selection before they insert it, so that the drop point is found again
    //          afterwards: as an offset in the value of a text control, or a range that follows the deletion.
    if is_move && let Some(dragged_selection) = dragged_selection {
        let place = dragged_place;
        // NB: The range lives on the stack, where the conservative scan finds it.
        let drop_point = drop_text_control
            .is_none()
            .then(|| hooks::create_range(main_thread, drop_node, drop_offset, drop_node, drop_offset));

        if dragged_selection.is_editable
            && let Some(place) = place
        {
            delete_dragged_selection(main_thread, handler, document, place);
        }
        if !is_active_document_of(main_thread, handler, document) {
            return false;
        }

        match drop_point {
            None => {
                if let Some(Place::TextControl {
                    text_control,
                    start,
                    end,
                }) = place
                    && drop_text_control == Some(text_control)
                    && drop_offset >= end
                {
                    drop_offset -= end - start;
                }
            }
            Some(drop_point) => {
                // SAFETY: The range lives on the stack, see above.
                let (start, _) = range_boundary_points(main_thread, unsafe { drop_point.as_ref() });
                drop_node = NodeRef::from(start.0);
                drop_offset = start.1;
            }
        }
    }

    // Focus the text control or editing host that the text is dropped into, and put the caret at the drop point.
    let Some(focus_target) = drop_text_control.or_else(|| editing_host_of_drop_point(main_thread, drop_node)) else {
        return false;
    };
    run_focusing_steps_for(main_thread, focus_target);
    if !is_active_document_of(main_thread, handler, document) {
        return false;
    }

    let Some(target) = active_input_events_target(main_thread, document, Some(drop_text_control.unwrap_or(drop_node)))
    else {
        return false;
    };

    let mut text_length_before_drop_point = 0;
    match drop_text_control {
        Some(text_control) => set_the_selection_range(
            main_thread,
            text_control,
            Some(drop_offset),
            Some(drop_offset),
            SELECTION_DIRECTION_NONE,
            SelectionSource::Ui,
        ),
        None => {
            target.set_selection_anchor(main_thread, drop_node, drop_offset, false);
            text_length_before_drop_point = text_length_before(main_thread, focus_target, (drop_node, drop_offset));
        }
    }

    // FIXME: The beforeinput event for a drop into an editing host should carry a dataTransfer rather than data.
    let normalized_text = normalize_newlines(&text.to_utf16());
    if fire_beforeinput_event_for(
        main_thread,
        handler,
        InputType::InsertFromDrop,
        InputData::string(&normalized_text),
    ) == EventResult::Cancelled
    {
        return false;
    }
    if !is_active_document_of(main_thread, handler, document) {
        return false;
    }
    let Some(target) = active_input_events_target_of(main_thread, handler) else {
        return false;
    };

    target.insert_from_clipboard(
        main_thread,
        InputType::InsertFromDrop,
        InputData::string_with_html(&normalized_text, html),
    );

    // INTEROP: Blink, WebKit, and Gecko select the dropped text.
    match drop_text_control {
        Some(text_control) => {
            let end = text_control_core(&text_control).selection_end();
            set_the_selection_range(
                main_thread,
                text_control,
                Some(drop_offset),
                Some(end),
                SELECTION_DIRECTION_NONE,
                SelectionSource::Ui,
            );
        }
        None => {
            if let Some(selection) = get_selection(document)
                && let Some(focus) = selection.focus_point(main_thread)
                && focus_target.is_connected()
                && let Some(start) =
                    boundary_point_after_text_length(main_thread, focus_target, text_length_before_drop_point)
            {
                let _ = selection.set_base_and_extent(main_thread, start, focus);
            }
        }
    }

    true
}
