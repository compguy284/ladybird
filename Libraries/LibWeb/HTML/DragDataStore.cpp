/*
 * Copyright (c) 2024, Tim Flynn <trflynn89@serenityos.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Base64.h>
#include <LibGfx/Bitmap.h>
#include <LibWeb/Bindings/Wrappable.h>
#include <LibWeb/DOM/AbstractRange.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/DOM/RustFFI.h>
#include <LibWeb/HTML/DragDataStore.h>
#include <LibWeb/HTML/HTMLCanvasElement.h>
#include <LibWeb/HTML/HTMLImageElement.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/Page/Page.h>
#include <LibWeb/Painting/DragImageOverlay.h>
#include <LibWeb/Painting/PaintingRustBridge.h>

namespace Web::HTML {

struct DragDataStoreItemView {
    FlatPtr type_string;
    FlatPtr data;
    bool is_file;
};

struct NativeFileBytes {
    ByteBuffer* owner;
    u8 const* data;
    size_t length;
};

extern "C" {

// Defined in Bindings/Rust/src/html/drag_data_store.rs.
RustDragDataStore* web_rust_drag_data_store_create();
void web_rust_drag_data_store_unref(RustDragDataStore*);
void web_rust_drag_data_store_set_mode(RustDragDataStore const*, DragDataStore::Mode);
size_t web_rust_drag_data_store_size(RustDragDataStore const*);
DragDataStoreItemView web_rust_drag_data_store_item(RustDragDataStore const*, size_t index);
void web_rust_drag_data_store_file_data_as_base64(RustDragDataStore const*, size_t index, ErrorOr<String>*);
void web_rust_drag_data_store_add_text(RustDragDataStore const*, FlatPtr type_string, FlatPtr data);
void web_rust_drag_data_store_add_file(RustDragDataStore const*, FlatPtr type_string, NativeFileBytes data, FlatPtr name);

void web_drag_data_store_delete_byte_buffer(ByteBuffer*);
void web_drag_data_store_encode_file_data(ReadonlyBytes, ErrorOr<String>*);
DragImage* web_drag_data_store_generate_drag_image(DOM::Element&);
void web_drag_data_store_delete_drag_image(DragImage*);
DragImage* web_drag_data_store_generate_default_feedback(DOM::Element&, double drag_origin_x, double drag_origin_y, double* hot_spot_x, double* hot_spot_y);
DragImage* web_drag_data_store_generate_selection_feedback(DOM::Element&, DOM::AbstractRange&, double drag_origin_x, double drag_origin_y, double* hot_spot_x, double* hot_spot_y);
void web_drag_data_store_set_drag_image_overlay(DOM::Document&, DragImage const*, double hot_spot_x, double hot_spot_y, double x, double y);
}

NonnullRefPtr<DragDataStore> DragDataStore::create()
{
    return adopt_ref(*new DragDataStore(web_rust_drag_data_store_create()));
}

DragDataStore::DragDataStore(RustDragDataStore* store)
    : m_store(store)
{
}

DragDataStore::~DragDataStore()
{
    web_rust_drag_data_store_unref(m_store);
}

size_t DragDataStore::size() const
{
    return web_rust_drag_data_store_size(m_store);
}

void DragDataStore::set_mode(Mode mode)
{
    // These values match Mode in Bindings/Rust/src/html/drag_data_store.rs.
    static_assert(to_underlying(Mode::ReadWrite) == 0);
    static_assert(to_underlying(Mode::ReadOnly) == 1);
    static_assert(to_underlying(Mode::Protected) == 2);
    web_rust_drag_data_store_set_mode(m_store, mode);
}

void DragDataStore::add_text(Utf16FlyString const& type_string, Utf16String const& data)
{
    web_rust_drag_data_store_add_text(m_store, type_string.raw_identity(), data.raw_identity());
}

void DragDataStore::add_file(Utf16FlyString const& type_string, ByteBuffer data, Utf16String const& name)
{
    auto* owner = new ByteBuffer(move(data));
    auto bytes = owner->bytes();
    web_rust_drag_data_store_add_file(m_store, type_string.raw_identity(), { owner, bytes.data(), bytes.size() }, name.raw_identity());
}

DragDataStore::Item DragDataStore::item_at(size_t index) const
{
    auto item = web_rust_drag_data_store_item(m_store, index);
    return {
        Utf16FlyString::adopt_raw(item.type_string),
        Utf16String::adopt_raw(item.data),
        item.is_file,
    };
}

ErrorOr<String> DragDataStore::file_data_as_base64(size_t index) const
{
    ErrorOr<String> result { String {} };
    web_rust_drag_data_store_file_data_as_base64(m_store, index, &result);
    return result;
}

void web_drag_data_store_delete_byte_buffer(ByteBuffer* owner)
{
    delete owner;
}

static Optional<DragImage> generate_drag_image(DOM::Element& element)
{
    if (auto* image_element = as_if<HTMLImageElement>(element)) {
        CSSPixelSize natural_size { image_element->natural_width(), image_element->natural_height() };
        if (natural_size.is_empty())
            return DragImage {};
        auto device_pixels_per_css_pixel = element.document().page().client().device_pixels_per_css_pixel();
        return DragImage { shown_image_of(*image_element)->default_frame(natural_size.to_type<double>().scaled(device_pixels_per_css_pixel).to_rounded<int>()), natural_size };
    }

    if (auto* canvas = as_if<HTMLCanvasElement>(element)) {
        canvas->prepare_for_compositing();
        auto frame = canvas->get_frame_from_surface();
        if (!frame.has_value())
            return {};
        auto size = frame->size().to_type<CSSPixels>();
        return DragImage { move(frame), size };
    }

    auto raster = element.document().rasterize_element(element);
    if (!raster.has_value())
        return {};
    return DragImage { move(raster->frame), raster->size };
}

DragImage* web_drag_data_store_generate_drag_image(DOM::Element& element)
{
    auto image = generate_drag_image(element);
    if (!image.has_value())
        return nullptr;
    return new DragImage { image.release_value() };
}

void web_drag_data_store_delete_drag_image(DragImage* image)
{
    delete image;
}

DragImage* web_drag_data_store_generate_default_feedback(DOM::Element& element, double drag_origin_x, double drag_origin_y, double* hot_spot_x, double* hot_spot_y)
{
#if defined(AK_OS_MACOS)
    static constexpr CSSPixels MAXIMUM_IMAGE_DIMENSION = 400;
#else
    static constexpr CSSPixels MAXIMUM_IMAGE_DIMENSION = 200;
#endif
    Optional<CSSPixelSize> maximum_size;
    if (is<HTMLImageElement>(element))
        maximum_size = CSSPixelSize { MAXIMUM_IMAGE_DIMENSION, MAXIMUM_IMAGE_DIMENSION };
    CSSPixelPoint drag_origin { CSSPixels(drag_origin_x), CSSPixels(drag_origin_y) };
    auto raster = element.document().rasterize_element(element, maximum_size, drag_origin);
    if (!raster.has_value())
        return nullptr;
    *hot_spot_x = raster->point_in_raster.x().to_double();
    *hot_spot_y = raster->point_in_raster.y().to_double();
    return new DragImage { move(raster->frame), raster->size };
}

// https://html.spec.whatwg.org/multipage/dnd.html#drag-data-store-default-feedback
// INTEROP: Like Blink and Gecko, the default feedback of a dragged selection is the selected content as it renders, but
//          without the highlight of the selection and the backgrounds behind it, cut to the part that is in the viewport.
//          The range is the selected content, and the element the one that contains it, or the text control whose
//          selection it is.
DragImage* web_drag_data_store_generate_selection_feedback(DOM::Element& element, DOM::AbstractRange& range, double drag_origin_x, double drag_origin_y, double* hot_spot_x, double* hot_spot_y)
{
    auto& document = element.document();
    auto navigable = document.navigable();
    if (!navigable)
        return nullptr;

    CSSPixelPoint drag_origin { CSSPixels(drag_origin_x), CSSPixels(drag_origin_y) };
    auto raster = document.rasterize_element(element, {}, drag_origin, Painting::ElementRasterContent::SelectionDragImage);
    if (!raster.has_value() || raster->size.is_empty())
        return nullptr;

    // NB: The raster is of the element's box and everything it draws, of which only the selected content is wanted. Keep
    //     the parts of the raster that the rectangles of the selection cover in the viewport.
    Vector<Gfx::DoubleRect> client_rects;
    DOM::RustFFI::rust_dom_range_client_rects(&range, &client_rects, [](void* client_rects, DOM::RustFFI::ClientRect rect) {
        static_cast<Vector<Gfx::DoubleRect>*>(client_rects)->append({ rect.x, rect.y, rect.width, rect.height });
    });
    Gfx::DoubleRect viewport_rect { {}, navigable->viewport_rect().size().to_type<double>() };
    Gfx::DoubleRect raster_rect { {}, raster->size.to_type<double>() };
    auto offset_in_raster = (raster->point_in_raster - drag_origin).to_type<double>();
    Vector<Gfx::DoubleRect> rects_in_raster;
    Optional<Gfx::DoubleRect> bounds;
    for (auto rect : client_rects) {
        rect.intersect(viewport_rect);
        rect.translate_by(offset_in_raster);
        rect.intersect(raster_rect);
        if (rect.is_empty())
            continue;
        rects_in_raster.append(rect);
        bounds = bounds.has_value() ? bounds->united(rect) : rect;
    }
    if (!bounds.has_value())
        return nullptr;

    auto const& frame = raster->frame;
    auto device_pixels_per_raster_pixel = frame.width() / raster->size.width().to_double();
    auto to_device_rect = [&](Gfx::DoubleRect const& rect) {
        auto device_rect = Gfx::enclosing_int_rect(rect.scaled(device_pixels_per_raster_pixel).to_type<float>());
        return device_rect.intersected(frame.rect());
    };
    auto device_bounds = to_device_rect(*bounds);
    if (device_bounds.is_empty())
        return nullptr;

    auto bitmap = Gfx::Bitmap::create_shareable(frame.format(), frame.alpha_type(), device_bounds.size());
    if (bitmap.is_error())
        return nullptr;
    // NB: A new shareable bitmap is transparent.
    auto source_pixels = frame.pixels();
    for (auto const& rect : rects_in_raster) {
        auto device_rect = to_device_rect(rect);
        for (int y = device_rect.top(); y < device_rect.bottom(); ++y) {
            auto const* source = source_pixels.offset_pointer(y * frame.pitch() + device_rect.left() * sizeof(u32));
            auto* destination = bitmap.value()->scanline_u8(y - device_bounds.top()) + (device_rect.left() - device_bounds.left()) * sizeof(u32);
            memcpy(destination, source, device_rect.width() * sizeof(u32));
        }
    }

    auto image_frame = Gfx::DecodedImageFrame::create(bitmap.value());
    if (image_frame.is_error())
        return nullptr;

    auto image_rect = device_bounds.to_type<double>().scaled(1 / device_pixels_per_raster_pixel).to_type<CSSPixels>();
    auto hot_spot = raster->point_in_raster - image_rect.location();
    *hot_spot_x = hot_spot.x().to_double();
    *hot_spot_y = hot_spot.y().to_double();
    return new DragImage { image_frame.release_value(), image_rect.size() };
}

void web_drag_data_store_set_drag_image_overlay(DOM::Document& document, DragImage const* image, double hot_spot_x, double hot_spot_y, double x, double y)
{
    if (!image) {
        document.set_drag_image_overlay({});
        return;
    }
    if (!image->frame.has_value())
        return;
    CSSPixelPoint position { CSSPixels(x), CSSPixels(y) };
    CSSPixelPoint hot_spot { CSSPixels(hot_spot_x), CSSPixels(hot_spot_y) };
    document.set_drag_image_overlay(Painting::DragImageOverlay { *image->frame, { position - hot_spot, image->size } });
}

void web_drag_data_store_encode_file_data(ReadonlyBytes bytes, ErrorOr<String>* result)
{
    *result = AK::encode_base64(bytes);
}

}
