/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! The size, margins and orientation of the pages a document is printed on, as its @page rules set them.
//! https://drafts.csswg.org/css-page-3/

use crate::css::absolutize::ElementFacts;
use crate::css::css_enums::keyword;
use crate::css::descriptor_block::DescriptorBlockData;
use crate::css::descriptor_metadata::descriptor_metadata;
use crate::css::parser::syntax_parser::{PageSelectorContext, PageSelectorSpecificity};
use crate::css::rule::FfiRuleTraversalOrder;
use crate::css::rule::NativeRuleType;
use crate::css::rule::read::RuleRef;
use crate::css::static_data::StaticArc;
use crate::css::style_compute::{FfiLengthResolutionContext, absolute_length_to_px, absolutize_length};
use crate::css::style_sheet::{NativeStyleSheet, cascade_layer_order};
use crate::css::style_value::StyleValueData;
use crate::css::style_value_arc::StyleValueArc;
use crate::dom::bindings::OnMainThreadByContract;
use crate::dom::node::NodeCell;
use std::collections::HashMap;
use std::ffi::c_void;
use std::sync::OnceLock;

/// The id of @page among the at-rules with descriptors, AtRuleID::Page.
const PAGE_AT_RULE: u8 = 1;

/// How a page is turned as it is presented, which its page-orientation descriptor sets.
/// https://drafts.csswg.org/css-page-3/#page-orientation-prop
pub const PAGE_ORIENTATION_UPRIGHT: u8 = 0;
pub const PAGE_ORIENTATION_ROTATE_LEFT: u8 = 1;
pub const PAGE_ORIENTATION_ROTATE_RIGHT: u8 = 2;

/// The page that the geometry of is resolved.
#[repr(C)]
pub struct FfiPageContext {
    /// The index of the page in the document, starting from 0.
    pub index: usize,
    /// Whether the first page of the document is a left page, as it is when the document progresses from right to left.
    pub first_page_is_left: bool,
    /// Whether the page is blank, as a page that a forced break inserts to start the next page on the side it asks for
    /// is.
    pub is_blank: bool,
}

/// The size and margins of a page, in CSS pixels, and how it is turned as it is presented. As an input, the size and
/// margins that the user agent prints on, where the document's @page rules leave them be.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct FfiPageGeometry {
    pub width: f64,
    pub height: f64,
    pub margin_top: f64,
    pub margin_right: f64,
    pub margin_bottom: f64,
    pub margin_left: f64,
    /// A PAGE_ORIENTATION_*.
    pub orientation: u8,
}

/// The ids of the descriptors of @page that the geometry of a page reads.
struct PageDescriptorIds {
    size: u8,
    margin_top: u8,
    margin_right: u8,
    margin_bottom: u8,
    margin_left: u8,
    page_orientation: u8,
}

fn page_descriptor_ids() -> &'static PageDescriptorIds {
    static IDS: OnceLock<PageDescriptorIds> = OnceLock::new();
    IDS.get_or_init(|| {
        let id = |name: &str| {
            let name: Vec<u16> = name.encode_utf16().collect();
            descriptor_metadata(PAGE_AT_RULE, &name)
                .expect("@page has the descriptor")
                .id
        };
        PageDescriptorIds {
            size: id("size"),
            margin_top: id("margin-top"),
            margin_right: id("margin-right"),
            margin_bottom: id("margin-bottom"),
            margin_left: id("margin-left"),
            page_orientation: id("page-orientation"),
        }
    })
}

/// The values of the descriptors of @page that the geometry of a page reads, as the cascade decides them.
#[derive(Default)]
struct CascadedPageDescriptors {
    size: Option<StyleValueArc>,
    margin_top: Option<StyleValueArc>,
    margin_right: Option<StyleValueArc>,
    margin_bottom: Option<StyleValueArc>,
    margin_left: Option<StyleValueArc>,
    page_orientation: Option<StyleValueArc>,
}

impl CascadedPageDescriptors {
    /// Takes the descriptors of a block that wins over every block taken before it.
    fn take(&mut self, block: &DescriptorBlockData) {
        let ids = page_descriptor_ids();
        for descriptor in block.descriptors.iter() {
            let slot = match descriptor.id {
                id if id == ids.size => &mut self.size,
                id if id == ids.margin_top => &mut self.margin_top,
                id if id == ids.margin_right => &mut self.margin_right,
                id if id == ids.margin_bottom => &mut self.margin_bottom,
                id if id == ids.margin_left => &mut self.margin_left,
                id if id == ids.page_orientation => &mut self.page_orientation,
                _ => continue,
            };
            *slot = Some(descriptor.value.clone());
        }
    }
}

/// The @page rules of `sheets` that match `page`, in the order of the cascade: by cascade layer, by the specificity of
/// their page selectors, and by their order in the document.
/// https://drafts.csswg.org/css-page-3/#cascading-and-page-context
fn cascaded_page_descriptors(sheets: &[&NativeStyleSheet], page: &PageSelectorContext<'_>) -> CascadedPageDescriptors {
    struct MatchedRule {
        layer_rank: usize,
        specificity: PageSelectorSpecificity,
        order: usize,
        descriptors: StaticArc<DescriptorBlockData>,
    }

    let mut matched = Vec::new();
    let mut layer_ranks: Option<HashMap<Vec<u16>, usize>> = None;
    for sheet in sheets {
        sheet.visit_effective_rule_data(
            FfiRuleTraversalOrder::Preorder,
            &[],
            &mut |rule: RuleRef<'_>, prefix, _| {
                if rule.rule_type() != NativeRuleType::Page {
                    return;
                }
                let Some(specificity) = rule.page_selectors().and_then(|selectors| selectors.match_page(page)) else {
                    return;
                };
                let Some(descriptors) = rule.descriptors() else {
                    return;
                };
                // Unlayered rules win over those of every layer.
                let layer_rank = if prefix.is_empty() {
                    usize::MAX
                } else {
                    let ranks = layer_ranks.get_or_insert_with(|| {
                        cascade_layer_order(sheets.iter().copied().filter(|sheet| sheet.media().matches()))
                            .into_iter()
                            .enumerate()
                            .map(|(rank, name)| (name, rank))
                            .collect()
                    });
                    let Some(&rank) = ranks.get(prefix) else {
                        return;
                    };
                    rank
                };
                matched.push(MatchedRule {
                    layer_rank,
                    specificity,
                    order: matched.len(),
                    descriptors,
                });
            },
        );
    }
    // FIXME: Let important descriptors win over normal ones, in the reverse order of cascade layers.
    matched.sort_by_key(|rule| (rule.layer_rank, rule.specificity, rule.order));

    let mut cascaded = CascadedPageDescriptors::default();
    for rule in &matched {
        cascaded.take(&rule.descriptors);
    }
    cascaded
}

/// The width and height of a page size keyword, in CSS pixels, upright.
/// https://drafts.csswg.org/css-page-3/#typedef-page-size-page-size
fn named_page_size(keyword: u16) -> Option<(f64, f64)> {
    const PX_PER_MM: f64 = 96.0 / 25.4;
    const PX_PER_IN: f64 = 96.0;
    let millimeters = |width: f64, height: f64| Some((width * PX_PER_MM, height * PX_PER_MM));
    let inches = |width: f64, height: f64| Some((width * PX_PER_IN, height * PX_PER_IN));
    match keyword {
        keyword::A5 => millimeters(148.0, 210.0),
        keyword::A4 => millimeters(210.0, 297.0),
        keyword::A3 => millimeters(297.0, 420.0),
        keyword::B5 => millimeters(176.0, 250.0),
        keyword::B4 => millimeters(250.0, 353.0),
        keyword::JIS_B5 => millimeters(182.0, 257.0),
        keyword::JIS_B4 => millimeters(257.0, 364.0),
        keyword::LETTER => inches(8.5, 11.0),
        keyword::LEGAL => inches(8.5, 14.0),
        keyword::LEDGER => inches(11.0, 17.0),
        _ => None,
    }
}

/// A length or percentage in CSS pixels, with percentages of `percentage_basis`, or none for any other value.
fn resolve_length_percentage(
    value: &StyleValueData,
    percentage_basis: f64,
    context: Option<&FfiLengthResolutionContext>,
) -> Option<f64> {
    match value {
        StyleValueData::Length { value, unit } => match context {
            Some(context) => {
                let result = absolutize_length(*value, usize::from(*unit), context);
                result.handled.then_some(result.px)
            }
            None => absolute_length_to_px(*value, *unit),
        },
        StyleValueData::Percentage { value } => Some(percentage_basis * value / 100.0),
        StyleValueData::Calculated(_) => {
            crate::css::calc::resolve_calculated_length_percentage_with_context(value, percentage_basis, context?)
        }
        _ => None,
    }
}

/// The width and height that the size descriptor `value` gives a page, which is `user_agent_size` where it leaves the
/// size to the user agent.
/// https://drafts.csswg.org/css-page-3/#page-size-prop
fn resolve_page_size(
    value: &StyleValueData,
    user_agent_size: (f64, f64),
    context: Option<&FfiLengthResolutionContext>,
) -> Option<(f64, f64)> {
    let oriented = |(width, height): (f64, f64), orientation: u16| match orientation {
        keyword::LANDSCAPE => (width.max(height), width.min(height)),
        keyword::PORTRAIT => (width.min(height), width.max(height)),
        _ => (width, height),
    };
    let length = |value: &StyleValueData| match value {
        StyleValueData::Length { .. } | StyleValueData::Calculated(_) => resolve_length_percentage(value, 0.0, context),
        _ => None,
    };
    match value {
        // auto: The page box will be set to a size and orientation chosen by the UA.
        StyleValueData::Keyword { keyword: keyword::AUTO } => Some(user_agent_size),
        // landscape, portrait: The page box will be set to the same size as the target page sheet, turned so that its
        // longer sides are horizontal or vertical.
        StyleValueData::Keyword {
            keyword: orientation @ (keyword::LANDSCAPE | keyword::PORTRAIT),
        } => Some(oriented(user_agent_size, *orientation)),
        StyleValueData::Keyword { keyword } => named_page_size(*keyword),
        // A single length sets both the width and the height.
        StyleValueData::Length { .. } | StyleValueData::Calculated(_) => length(value).map(|side| (side, side)),
        StyleValueData::ValueList { values, .. } => match values.as_slice() {
            [first, second] => {
                let (first, second) = (first.data(), second.data());
                if let (Some(width), Some(height)) = (length(first), length(second)) {
                    return Some((width, height));
                }
                let (StyleValueData::Keyword { keyword: size }, StyleValueData::Keyword { keyword: orientation }) =
                    (first, second)
                else {
                    return None;
                };
                named_page_size(*size).map(|size| oriented(size, *orientation))
            }
            _ => None,
        },
        _ => None,
    }
}

/// Resolves the geometry of `page` from the @page rules of `sheets`, with what they leave to the user agent from
/// `user_agent`.
pub(crate) fn resolve_page_geometry(
    sheets: &[&NativeStyleSheet],
    page: &FfiPageContext,
    user_agent: &FfiPageGeometry,
    context: Option<&FfiLengthResolutionContext>,
) -> FfiPageGeometry {
    // https://drafts.csswg.org/css-page-3/#progression
    // In a document that progresses from left to right, the first page is a right page, and the pages alternate.
    let is_left = (page.index % 2 == 0) == page.first_page_is_left;
    // FIXME: Name pages after the page property of the boxes they start with.
    let selector_context = PageSelectorContext {
        name: None,
        is_first: page.index == 0,
        is_left,
        is_blank: page.is_blank,
    };
    let cascaded = cascaded_page_descriptors(sheets, &selector_context);

    let mut geometry = *user_agent;
    if let Some((width, height)) = cascaded
        .size
        .as_deref()
        .and_then(|size| resolve_page_size(size, (user_agent.width, user_agent.height), context))
    {
        geometry.width = width;
        geometry.height = height;
    }

    // https://drafts.csswg.org/css-page-3/#page-model
    // Percentages of the margins of a page refer to its page box: to its width for the left and right margins, and to
    // its height for the top and bottom margins.
    // NB: As in a block whose width is auto, a margin that is auto is 0.
    let margin = |value: &Option<StyleValueArc>, basis: f64, user_agent: f64| match value.as_deref() {
        None => user_agent,
        Some(StyleValueData::Keyword { keyword: keyword::AUTO }) => 0.0,
        Some(value) => resolve_length_percentage(value, basis, context).unwrap_or(user_agent),
    };
    geometry.margin_top = margin(&cascaded.margin_top, geometry.height, user_agent.margin_top);
    geometry.margin_right = margin(&cascaded.margin_right, geometry.width, user_agent.margin_right);
    geometry.margin_bottom = margin(&cascaded.margin_bottom, geometry.height, user_agent.margin_bottom);
    geometry.margin_left = margin(&cascaded.margin_left, geometry.width, user_agent.margin_left);

    geometry.orientation = match cascaded.page_orientation.as_deref() {
        Some(StyleValueData::Keyword {
            keyword: keyword::ROTATE_LEFT,
        }) => PAGE_ORIENTATION_ROTATE_LEFT,
        Some(StyleValueData::Keyword {
            keyword: keyword::ROTATE_RIGHT,
        }) => PAGE_ORIENTATION_ROTATE_RIGHT,
        _ => PAGE_ORIENTATION_UPRIGHT,
    };
    geometry
}

/// Resolves the geometry of `page` from the @page rules of `sheets`, the active style sheets of a document in order,
/// into `result`. Lengths resolve as those of `root_element`, the root element of the document, do, or only absolute
/// lengths do if it is null.
///
/// # Safety
///
/// The array and its sheets, and a non-null root element whose style is up to date, must be live for this call, which
/// must be made on the main thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rust_css_resolve_page_geometry(
    sheets: *const *const NativeStyleSheet,
    count: usize,
    page: &FfiPageContext,
    user_agent: &FfiPageGeometry,
    root_element: *const c_void,
    result: &mut FfiPageGeometry,
) {
    // SAFETY: Guaranteed by the caller.
    let sheets: Vec<&NativeStyleSheet> = unsafe { ak::slice_from_raw_parts(sheets, count) }
        .iter()
        .map(|&sheet| unsafe { &*sheet })
        .collect();
    // https://drafts.csswg.org/css-page-3/#page-properties
    // NB: Lengths in the page context resolve against the initial values of the document, as its root element's own do.
    // SAFETY: Guaranteed by the caller, whose node is its cell.
    let context = unsafe { root_element.cast::<NodeCell>().as_ref() }.map(|root_element| {
        // SAFETY: Guaranteed by the caller.
        let cx = unsafe { OnMainThreadByContract::new() };
        ElementFacts::of_script_call(cx, root_element)
            .length_resolution_context_and_color_scheme()
            .0
    });
    *result = resolve_page_geometry(&sheets, page, user_agent, context.as_ref());
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::css::parser::syntax_parser::{PageSelectorList, parse_page_selector_list};

    fn selectors(source: &str) -> PageSelectorList {
        PageSelectorList::new(parse_page_selector_list(source.as_bytes()).unwrap())
    }

    fn page(index: usize) -> PageSelectorContext<'static> {
        PageSelectorContext {
            name: None,
            is_first: index == 0,
            is_left: index % 2 == 1,
            is_blank: false,
        }
    }

    #[test]
    fn page_selectors_match_by_side_and_position() {
        assert!(selectors("").match_page(&page(0)).is_some());
        assert!(selectors(":first").match_page(&page(0)).is_some());
        assert!(selectors(":first").match_page(&page(1)).is_none());
        assert!(selectors(":right").match_page(&page(0)).is_some());
        assert!(selectors(":left").match_page(&page(0)).is_none());
        assert!(selectors(":left").match_page(&page(1)).is_some());
        assert!(selectors(":left:first").match_page(&page(0)).is_none());
        assert!(selectors(":left, :first").match_page(&page(0)).is_some());
        assert!(selectors(":blank").match_page(&page(0)).is_none());
        assert!(selectors("chapter").match_page(&page(0)).is_none());

        let name: Vec<u16> = "chapter".encode_utf16().collect();
        let named = PageSelectorContext {
            name: Some(&name),
            ..page(0)
        };
        assert!(selectors("chapter:first").match_page(&named).is_some());
        assert!(selectors("Chapter").match_page(&named).is_none());
    }

    #[test]
    fn page_selector_specificity_counts_names_then_first_and_blank_then_sides() {
        let name: Vec<u16> = "chapter".encode_utf16().collect();
        let named_first = PageSelectorContext {
            name: Some(&name),
            ..page(0)
        };
        let specificity = |source| selectors(source).match_page(&named_first).unwrap();
        assert!(specificity("") < specificity(":right"));
        assert!(specificity(":right") < specificity(":first"));
        assert!(specificity(":first") < specificity(":first:right"));
        assert!(specificity(":first:right") < specificity("chapter"));
        // A list takes the specificity of its most specific selector that matches.
        assert_eq!(specificity(":left, :first, :right"), specificity(":first"));
    }

    #[test]
    fn named_page_sizes_are_upright() {
        let (width, height) = named_page_size(keyword::LETTER).unwrap();
        assert_eq!((width, height), (816.0, 1056.0));
        for size in [
            keyword::A5,
            keyword::A4,
            keyword::A3,
            keyword::B5,
            keyword::B4,
            keyword::JIS_B5,
            keyword::JIS_B4,
            keyword::LEGAL,
            keyword::LEDGER,
        ] {
            let (width, height) = named_page_size(size).unwrap();
            assert!(width < height);
        }
        assert!(named_page_size(keyword::AUTO).is_none());
    }
}
