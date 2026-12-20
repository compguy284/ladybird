/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! Rasters of the pages a document laid out for printing prints on. Its display list draws the pages one under another,
//! and a page is a raster of the part of it that the page shows, on paper of its own.

use crate::display_list::commands::{ClipMode, ReplayClip};
use crate::display_list::raster_inside_context::RasterInsideContext;
use crate::display_list::replay::{Paint, PaintSource, ReplayPainter, Shape};
use libgfx_rust::{Color, CornerRadii, FloatRect};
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
