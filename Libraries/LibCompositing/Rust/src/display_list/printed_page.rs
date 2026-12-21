/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! Rasters of the pages a document laid out for printing prints on, and pages of PDF documents. Its display list draws
//! the pages one under another, and a page is a raster of the part of it that the page shows, on paper of its own.

use crate::display_list::commands::{ClipMode, ReplayClip};
use crate::display_list::raster_inside_context::RasterInsideContext;
use crate::display_list::replay::{Paint, PaintSource, ReplayPainter, Shape};
use libgfx_rust::{Color, CornerRadii, FloatRect, FloatSize};
use libipc_rust::wire::{Decode, Encode};

#[derive(Clone, Copy, Debug, PartialEq, Encode, Decode)]
pub struct PrintedPage {
    /// What the display list draws, at the scale of the raster of the page, from where the part that the page shows
    /// lands in the raster.
    pub inside_context: RasterInsideContext,
    /// The page area of the page, in pixels of the raster, which nothing that the display list draws reaches out of.
    pub page_area: FloatRect,
    /// The color of the paper, under what the display list draws.
    pub paper_color: Color,
}

/// The most pages of a PDF document, as many as layout fragments a document across.
pub const MAXIMUM_PDF_PAGE_COUNT: usize = 10_000;

/// The largest side of a page of a PDF document, 200 inches in points, which PDF readers need not show past.
pub const MAXIMUM_PDF_PAGE_SIDE: f32 = 14400.0;

/// A page of a PDF document, which draws a printed page on paper as big as `paper_size`, in points. The coordinates of
/// the page are points, and its origin is the top left of the paper.
#[derive(Clone, Copy, Debug, PartialEq, Encode, Decode)]
pub struct PrintedPdfPage {
    pub paper_size: FloatSize,
    pub page: PrintedPage,
}

impl PrintedPdfPage {
    pub fn is_valid(&self) -> bool {
        let is_valid_side = |side: f32| side.is_finite() && side > 0.0 && side <= MAXIMUM_PDF_PAGE_SIDE;
        is_valid_side(self.paper_size.width) && is_valid_side(self.paper_size.height) && self.page.is_valid()
    }
}

impl PrintedPage {
    pub fn is_valid(&self) -> bool {
        let page_area = self.page_area;
        [page_area.x, page_area.y, page_area.width, page_area.height]
            .iter()
            .all(|value| value.is_finite())
            && page_area.width >= 0.0
            && page_area.height >= 0.0
    }

    /// Paints the paper and clips to the page area, which the next `pop` of the painter takes away. The painter's
    /// matrix must be the identity.
    pub fn begin_page<P: ReplayPainter + ?Sized>(&self, painter: &mut P) {
        painter.fill(
            &Shape::EverythingInsideClip,
            &Paint::new(PaintSource::Color(self.paper_color)),
        );
        painter.push_clip(&ReplayClip {
            rect: self.page_area,
            corner_radii: CornerRadii::default(),
            mode: ClipMode::Intersect,
            anti_aliased: false,
        });
    }
}
