/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! The size and margins of the pages a document prints to, from its @page rules.
//! https://drafts.csswg.org/css-page-3/

use crate::css::css_enums::keyword;
use crate::css::descriptor_block::DescriptorBlockData;
use crate::css::parser::syntax_parser::{PageFacts, PageSpecificity};
use crate::css::rule::{FfiRuleTraversalOrder, NativeRuleType};
use crate::css::style_sheet::{NativeStyleSheet, cascade_layer_order};
use crate::css::style_value::StyleValueData;
use std::collections::HashMap;
use std::sync::Arc;

/// The size of a page box and its margins, in CSS pixels.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
#[repr(C)]
pub struct FfiPageGeometry {
    pub width: f64,
    pub height: f64,
    pub margin_top: f64,
    pub margin_right: f64,
    pub margin_bottom: f64,
    pub margin_left: f64,
}

/// The font size em and rem resolve against in @page rules: that of the page context, which inherits from nothing and
/// so has the initial `medium`.
const PAGE_CONTEXT_FONT_SIZE: f64 = 16.0;

const CSS_PIXELS_PER_MILLIMETER: f64 = 96.0 / 25.4;
const CSS_PIXELS_PER_INCH: f64 = 96.0;

/// The width and height of a portrait page of a `<page-size>`, in CSS pixels.
// https://drafts.csswg.org/css-page-3/#typedef-page-size-page-size
fn page_size_dimensions(page_size: u16) -> Option<(f64, f64)> {
    let millimeters =
        |width: f64, height: f64| Some((width * CSS_PIXELS_PER_MILLIMETER, height * CSS_PIXELS_PER_MILLIMETER));
    let inches = |width: f64, height: f64| Some((width * CSS_PIXELS_PER_INCH, height * CSS_PIXELS_PER_INCH));
    match page_size {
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

/// A length in an @page rule, in CSS pixels, or none for one that cannot be resolved there.
fn resolve_length(value: &StyleValueData) -> Option<f64> {
    match value {
        StyleValueData::Length { value, unit } => {
            if let Some(pixels) = crate::css::style_compute::absolute_length_to_px(*value, *unit) {
                return Some(pixels);
            }
            if *unit == crate::css::style_compute::em_length_unit()
                || *unit == crate::css::style_compute::rem_length_unit()
            {
                return Some(value * PAGE_CONTEXT_FONT_SIZE);
            }
            // FIXME: Resolve the other relative units against the page context.
            None
        }
        StyleValueData::Calculated { .. } => crate::css::calc::resolve_calculated_raw_length_without_context(value),
        _ => None,
    }
}

/// A margin, in CSS pixels, of which a percentage is of `basis`.
fn resolve_margin(value: &StyleValueData, basis: f64) -> Option<f64> {
    match value {
        StyleValueData::Percentage { value } => Some(value / 100.0 * basis),
        // FIXME: Resolve auto margins as css-page-3 describes, which centers the page area for the margin boxes.
        StyleValueData::Keyword { keyword: keyword::AUTO } => Some(0.0),
        // FIXME: Resolve calculations that mix lengths with percentages.
        _ => resolve_length(value),
    }
}

/// The width and height a `size` descriptor gives a page, from the size the user agent prints to when it gives none.
// https://drafts.csswg.org/css-page-3/#page-size-prop
fn resolve_size(value: &StyleValueData, default_size: (f64, f64)) -> Option<(f64, f64)> {
    let values: Vec<&StyleValueData> = match value {
        StyleValueData::ValueList { values, .. } => values.as_slice().iter().map(|value| value.data()).collect(),
        value => vec![value],
    };
    let orient = |(width, height): (f64, f64), landscape: bool| {
        let (short, long) = (width.min(height), width.max(height));
        if landscape { (long, short) } else { (short, long) }
    };
    match values.as_slice() {
        [StyleValueData::Keyword { keyword: keyword::AUTO }] => Some(default_size),
        [
            StyleValueData::Keyword {
                keyword: keyword::LANDSCAPE,
            },
        ] => Some(orient(default_size, true)),
        [
            StyleValueData::Keyword {
                keyword: keyword::PORTRAIT,
            },
        ] => Some(orient(default_size, false)),
        [StyleValueData::Keyword { keyword: page_size }] => page_size_dimensions(*page_size),
        [
            StyleValueData::Keyword { keyword: page_size },
            StyleValueData::Keyword { keyword: orientation },
        ] => Some(orient(
            page_size_dimensions(*page_size)?,
            *orientation == keyword::LANDSCAPE,
        )),
        [length] => {
            let length = resolve_length(length)?;
            Some((length, length))
        }
        [width, height] => Some((resolve_length(width)?, resolve_length(height)?)),
        _ => None,
    }
}

/// Applies the descriptors of @page rules to a page, in cascade order: the later of two rules that set a descriptor
/// wins.
fn resolve_page_geometry<'a>(
    descriptor_blocks: impl IntoIterator<Item = &'a DescriptorBlockData>,
    default_geometry: FfiPageGeometry,
) -> FfiPageGeometry {
    let mut size: Option<&StyleValueData> = None;
    let mut margins: [Option<&StyleValueData>; 4] = [None; 4];
    for block in descriptor_blocks {
        for descriptor in block.descriptors.as_slice() {
            let value = descriptor.value.as_ref();
            match descriptor.name.units() {
                name if name == utf16("size") => size = Some(value),
                name if name == utf16("margin-top") => margins[0] = Some(value),
                name if name == utf16("margin-right") => margins[1] = Some(value),
                name if name == utf16("margin-bottom") => margins[2] = Some(value),
                name if name == utf16("margin-left") => margins[3] = Some(value),
                // FIXME: Support the other descriptors, such as page-orientation, and the properties of the page
                //        context.
                _ => {}
            }
        }
    }

    let default_size = (default_geometry.width, default_geometry.height);
    let (width, height) = size
        .and_then(|size| resolve_size(size, default_size))
        .unwrap_or(default_size);
    // Percentages of the margins are of the page box's width for left and right, and its height for top and bottom.
    let margin = |index: usize, basis: f64, default: f64| {
        margins[index]
            .and_then(|value| resolve_margin(value, basis))
            .unwrap_or(default)
    };
    FfiPageGeometry {
        width,
        height,
        margin_top: margin(0, height, default_geometry.margin_top),
        margin_right: margin(1, width, default_geometry.margin_right),
        margin_bottom: margin(2, height, default_geometry.margin_bottom),
        margin_left: margin(3, width, default_geometry.margin_left),
    }
}

fn utf16(text: &str) -> Vec<u16> {
    text.encode_utf16().collect()
}

/// Resolves the geometry of a page from the @page rules of a document's active style sheets, in which the user
/// agent's own geometry is the least specific rule.
///
/// # Safety
/// The array and its sheets must be live for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn rust_style_sheets_resolve_page_geometry(
    sheets: *const *const NativeStyleSheet,
    count: usize,
    page: PageFacts,
    default_geometry: FfiPageGeometry,
) -> FfiPageGeometry {
    let sheets = if count == 0 {
        &[]
    } else {
        // SAFETY: Guaranteed by the caller.
        unsafe { ak::slice_from_raw_parts(sheets, count) }
    };
    let active_sheets = || {
        sheets
            .iter()
            // SAFETY: Guaranteed by the caller.
            .map(|&sheet| unsafe { &*sheet })
            .filter(|sheet| sheet.media.matches())
    };

    // https://drafts.csswg.org/css-page-3/#cascading-and-page-context
    // The rules that match the page cascade by their cascade layer, then by the specificity of their page selectors,
    // then by their order in the document.
    let mut ranks: Option<HashMap<Vec<u16>, usize>> = None;
    let mut matched: Vec<(usize, PageSpecificity, Arc<DescriptorBlockData>)> = Vec::new();
    for sheet in active_sheets() {
        sheet.visit_effective_rule_data(FfiRuleTraversalOrder::Preorder, &[], &mut |rule, prefix, _| {
            if rule.rule_type() != NativeRuleType::Page {
                return;
            }
            let Some(specificity) = rule
                .page_selectors()
                .and_then(|selectors| selectors.matching_specificity(page))
            else {
                return;
            };
            let Some(descriptors) = rule.descriptors() else {
                return;
            };
            let rank = if prefix.is_empty() {
                usize::MAX
            } else {
                let ranks = ranks.get_or_insert_with(|| {
                    cascade_layer_order(active_sheets())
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
            matched.push((rank, specificity, descriptors));
        });
    }
    // NB: The sort is stable, so rules that tie keep their order in the document.
    matched.sort_by_key(|(rank, specificity, _)| (*rank, *specificity));
    resolve_page_geometry(matched.iter().map(|(_, _, block)| &**block), default_geometry)
}

#[cfg(test)]
mod tests {
    use super::*;

    const LETTER: FfiPageGeometry = FfiPageGeometry {
        width: 816.0,
        height: 1056.0,
        margin_top: 10.0,
        margin_right: 10.0,
        margin_bottom: 10.0,
        margin_left: 10.0,
    };

    fn keyword_value(keyword: u16) -> StyleValueData {
        StyleValueData::Keyword { keyword }
    }

    #[test]
    fn page_sizes_are_portrait_unless_asked_otherwise() {
        let (width, height) = resolve_size(&keyword_value(keyword::A4), (1.0, 1.0)).unwrap();
        assert!((width - 793.7).abs() < 0.1 && (height - 1122.5).abs() < 0.1);
        assert_eq!(
            resolve_size(&keyword_value(keyword::LANDSCAPE), (816.0, 1056.0)),
            Some((1056.0, 816.0))
        );
        assert_eq!(
            resolve_size(&keyword_value(keyword::AUTO), (816.0, 1056.0)),
            Some((816.0, 1056.0))
        );
    }

    #[test]
    fn margins_resolve_against_the_page_box() {
        assert_eq!(
            resolve_margin(&StyleValueData::Percentage { value: 10.0 }, 500.0),
            Some(50.0)
        );
        assert_eq!(resolve_margin(&keyword_value(keyword::AUTO), 500.0), Some(0.0));
        let em = StyleValueData::Length {
            value: 2.0,
            unit: crate::css::style_compute::em_length_unit(),
        };
        assert_eq!(resolve_margin(&em, 500.0), Some(32.0));
    }

    #[test]
    fn no_rules_leave_the_user_agent_geometry() {
        assert_eq!(resolve_page_geometry([], LETTER), LETTER);
    }
}
