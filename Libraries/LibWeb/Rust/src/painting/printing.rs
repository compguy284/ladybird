/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

//! The recording of a document laid out for printing, and the rasters and PDF documents of the pages it prints on. The
//! document is laid out on its pages one under another, and the raster of a page shows the part of the recording that
//! the page holds in its page area, on paper of its own.

use crate::compositor::connection::CompositorConnection;
use crate::css::css_pixels::{FfiCssPixelPoint, FfiCssPixelRect, FfiCssPixelSize};
use crate::painting::display_list::commands::{ContextRef, VISUAL_VIEWPORT_NODE_INDEX};
use crate::painting::drawn_image::DrawnImage;
use crate::painting::rasterize::{FfiTargetBitmap, RasterTarget, rasterize};
use crate::painting::record::RecordingOutput;
use libcompositing_rust::display_list::printed_page::{PrintedPage, PrintedPdfPage};
use libcompositing_rust::display_list::raster_inside_context::RasterInsideContext;
use libgfx_rust::{Color, FloatPoint, FloatRect, FloatSize};
use std::ffi::c_void;
use std::rc::Rc;

/// A recording of the whole of a document as it was laid out for printing, which its pages are rasterized from.
pub struct PrintedDocument {
    pub(crate) recording: RecordingOutput,
    /// The device pixels per CSS pixel of the recording.
    pub(crate) device_pixels_per_css_pixel: f64,
}

/// A page of a printed document, as its raster shows it.
#[derive(Clone, Copy)]
#[repr(C)]
pub struct FfiPrintedPageRaster {
    /// The part of the laid-out document that the page shows in its page area.
    pub document_rect: FfiCssPixelRect,
    /// Where the page area is on the page, which is the top left of the raster.
    pub page_area_origin: FfiCssPixelPoint,
    /// The pixels of the raster per CSS pixel of the page.
    pub pixels_per_css_pixel: f64,
    pub paper_color: Color,
}

/// A page of a printed document, as a PDF document of its pages shows it.
#[derive(Clone, Copy)]
#[repr(C)]
pub struct FfiPrintedPdfPage {
    /// The part of the laid-out document that the page shows in its page area.
    pub document_rect: FfiCssPixelRect,
    /// Where the page area is on the page.
    pub page_area_origin: FfiCssPixelPoint,
    pub paper_size: FfiCssPixelSize,
    pub paper_color: Color,
}

/// The points of a PDF document per CSS pixel.
pub const POINTS_PER_CSS_PIXEL: f64 = 72.0 / 96.0;

impl PrintedDocument {
    /// Has the compositor decode the still images that the document shows, and calls `on_done` once each of them is
    /// decoded, or cannot be. The compositor decodes those that its contexts draw, which a printed document does not,
    /// and lets go of their pixels after a while, so this comes before each raster of the document.
    pub(crate) fn decode_still_images(&self, connection: &CompositorConnection, on_done: impl FnOnce() + 'static) {
        fn let_go(on_done: Rc<impl FnOnce()>) {
            if let Some(on_done) = Rc::into_inner(on_done) {
                on_done();
            }
        }

        // NB: Each decode shares `on_done`, and the last one to let go of it calls it.
        let on_done = Rc::new(on_done);
        // FIXME: Decode an image that a display list draws at a reduced size at the size that the page prints it at.
        for image in self.recording.resources.with_vector_image_resources().images.values() {
            // NB: An animated image has pixels from the start.
            if let DrawnImage::Encoded(image) = image
                && !image.is_animated()
            {
                let on_done = on_done.clone();
                connection.decode_still_image(image, 1, move |_| let_go(on_done));
            }
        }
        let_go(on_done);
    }

    /// What the compositor rasterizes `page` of the document with.
    fn printed_page(&self, page: &FfiPrintedPageRaster) -> PrintedPage {
        let scale = page.pixels_per_css_pixel;
        let in_raster = |value: crate::css::css_pixels::CssPixels| (value.to_double() * scale) as f32;
        PrintedPage {
            inside_context: RasterInsideContext {
                context: ContextRef::spatial_only(VISUAL_VIEWPORT_NODE_INDEX),
                raster_scale: (scale / self.device_pixels_per_css_pixel) as f32,
                origin: FloatPoint {
                    x: in_raster(page.document_rect.x) - in_raster(page.page_area_origin.x),
                    y: in_raster(page.document_rect.y) - in_raster(page.page_area_origin.y),
                },
            },
            page_area: FloatRect::new(
                in_raster(page.page_area_origin.x),
                in_raster(page.page_area_origin.y),
                in_raster(page.document_rect.width),
                in_raster(page.document_rect.height),
            ),
            paper_color: page.paper_color,
        }
    }
}

/// Has the compositor rasterize `page` of `document` into `target_bitmap`, a shareable `Gfx::Bitmap` as big as the
/// page at the scale of the raster, and waits for it to.
///
/// # Safety
///
/// `target_bitmap` must be live for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn render_state_rasterize_printed_page(
    connection: &CompositorConnection,
    document: &PrintedDocument,
    page: &FfiPrintedPageRaster,
    target_bitmap: FfiTargetBitmap,
) -> bool {
    // SAFETY: Guaranteed by the caller.
    let target_bitmap = unsafe { target_bitmap.share() };
    let Some(tree) = document.recording.visual_context_tree.clone() else {
        return false;
    };
    // FIXME: Show the contents of scroll containers scrolled as far as they are on the screen.
    // FIXME: Draw the documents of iframes, which the compositor composites from contexts of their own.
    rasterize(
        connection,
        &document.recording.display_list(),
        tree,
        Vec::new(),
        document.recording.root_group_color,
        &document.recording.resources,
        RasterTarget::PrintedPage(target_bitmap, document.printed_page(page)),
    )
}

/// Has the compositor draw `pages` of `document`, of which there are `page_count`, into a PDF document, waits for it
/// to, and gives the bytes of the document to `receive`, with `receiver`. Answers whether it did.
///
/// # Safety
///
/// `pages` must point at as many pages as `page_count`, and `receive` must be callable with `receiver` for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn render_state_print_document_to_pdf(
    connection: &CompositorConnection,
    document: &PrintedDocument,
    pages: *const FfiPrintedPdfPage,
    page_count: usize,
    receiver: *mut c_void,
    receive: unsafe extern "C" fn(*mut c_void, *const u8, usize),
) -> bool {
    // SAFETY: Guaranteed by the caller.
    let pages = unsafe { std::slice::from_raw_parts(pages, page_count) };
    let Some(tree) = document.recording.visual_context_tree.clone() else {
        return false;
    };
    let pdf_pages = pages
        .iter()
        .map(|page| PrintedPdfPage {
            paper_size: FloatSize {
                width: (page.paper_size.width.to_double() * POINTS_PER_CSS_PIXEL) as f32,
                height: (page.paper_size.height.to_double() * POINTS_PER_CSS_PIXEL) as f32,
            },
            // NB: The points of the document are the pixels of its pages.
            page: document.printed_page(&FfiPrintedPageRaster {
                document_rect: page.document_rect,
                page_area_origin: page.page_area_origin,
                pixels_per_css_pixel: POINTS_PER_CSS_PIXEL,
                paper_color: page.paper_color,
            }),
        })
        .collect();
    let mut pdf = None;
    // FIXME: Show the contents of scroll containers scrolled as far as they are on the screen.
    // FIXME: Draw the documents of iframes, which the compositor composites from contexts of their own.
    let is_rasterized = rasterize(
        connection,
        &document.recording.display_list(),
        tree,
        Vec::new(),
        document.recording.root_group_color,
        &document.recording.resources,
        RasterTarget::Pdf(pdf_pages, &mut pdf),
    );
    if !is_rasterized {
        return false;
    }
    let Some(mapping) = pdf.and_then(|pdf| pdf.map_read_only().ok()) else {
        return false;
    };
    // SAFETY: Guaranteed by the caller, and the mapping holds as many bytes as it says.
    unsafe { receive(receiver, mapping.as_ptr(), mapping.len()) };
    true
}

/// # Safety
///
/// `document` must be a printed document that `render_state_record_printed_document` made and that is not destroyed
/// yet.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn render_state_printed_document_destroy(document: *mut PrintedDocument) {
    // SAFETY: Guaranteed by the caller.
    drop(unsafe { Box::from_raw(document) });
}
