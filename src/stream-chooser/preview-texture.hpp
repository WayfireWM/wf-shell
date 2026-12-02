#pragma once

#include <gtkmm.h>
#include <gdkmm/dmabuftexturebuilder.h>
#include <gdkmm/texturedownloader.h>
#include <gbm.h>
#include <unistd.h>
#include <iostream>
#include <vector>
#include <gsk/gsk.h>
#include <algorithm>

inline Glib::RefPtr<Gdk::Texture> create_preview_texture(
    gbm_bo *bo, Gtk::Picture& picture)
{
    if (!bo)
    {
        return {};
    }

    auto builder = Gdk::DmabufTextureBuilder::create();
    builder->set_display(Gdk::Display::get_default());
    builder->set_width(gbm_bo_get_width(bo));
    builder->set_height(gbm_bo_get_height(bo));
    builder->set_fourcc(gbm_bo_get_format(bo));
    builder->set_modifier(gbm_bo_get_modifier(bo));
    builder->set_n_planes(1);

    // Keep the DMA-BUF fd open for the lifetime of the imported texture.
    int fd = gbm_bo_get_fd(bo);
    if (fd < 0)
    {
        return {};
    }

    builder->set_fd(0, fd);
    builder->set_offset(0, gbm_bo_get_offset(bo, 0));
    builder->set_stride(0, gbm_bo_get_stride(bo));

    GError *error    = nullptr;
    auto raw_texture = gdk_dmabuf_texture_builder_build(
        builder->gobj(),
        [] (gpointer data)
    {
        close(GPOINTER_TO_INT(data));
    },
        GINT_TO_POINTER(fd), &error);

    if (!raw_texture)
    {
        close(fd);

        if (error)
        {
            std::cerr << error->message << std::endl;
            g_clear_error(&error);
        }

        return {};
    }

    auto captured_texture = Glib::wrap(raw_texture, false);

    auto width    = captured_texture->get_width();
    auto height   = captured_texture->get_height();
    auto native   = gtk_widget_get_native(GTK_WIDGET(picture.gobj()));
    auto renderer = native ? gtk_native_get_renderer(native) : nullptr;

    int target_width  = picture.get_width();
    int target_height = picture.get_height();

    if ((target_width <= 0) || (target_height <= 0))
    {
        target_width  = 500;
        target_height = 350;
    } else
    {
        target_width  *= picture.get_scale_factor();
        target_height *= picture.get_scale_factor();
    }

    const double scale = std::min({
        1.0,
        static_cast<double>(target_width) / width,
        static_cast<double>(target_height) / height
    });

    if ((scale < 1.0) && renderer &&
        gsk_renderer_is_realized(renderer) &&
        !GSK_IS_CAIRO_RENDERER(renderer))
    {
        int w = std::max(1, static_cast<int>(width * scale));
        int h = std::max(1, static_cast<int>(height * scale));

        graphene_rect_t bounds;
        graphene_rect_init(&bounds, 0, 0, w, h);

        auto node = gsk_texture_scale_node_new(
            captured_texture->gobj(), &bounds,
            GSK_SCALING_FILTER_TRILINEAR);

        auto preview = gsk_renderer_render_texture(
            renderer, node, &bounds);

        gsk_render_node_unref(node);

        if (preview)
        {
            return Glib::wrap(preview, false);
        }
    }

    // Fall back to CPU readback when GPU scaling is unavailable.
    gsize stride = static_cast<gsize>(width) * 4;

    std::vector<guint8> pixels(stride * height);

    Gdk::TextureDownloader downloader(captured_texture);
    downloader.set_format(Gdk::MemoryFormat::R8G8B8A8);
    downloader.download_into(pixels.data(), stride);

    auto bytes = Glib::Bytes::create(pixels.data(), pixels.size());

    auto texture_builder = Gdk::MemoryTextureBuilder::create();
    texture_builder->set_bytes(bytes);
    texture_builder->set_width(width);
    texture_builder->set_height(height);
    texture_builder->set_stride(stride);
    texture_builder->set_format(Gdk::MemoryFormat::R8G8B8A8);

    return texture_builder->build();
}
