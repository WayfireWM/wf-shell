#pragma once

#include <gtkmm.h>
#include <gdkmm/dmabuftexturebuilder.h>
#include <gdkmm/texturedownloader.h>
#include <gbm.h>
#include <unistd.h>
#include <cairomm/cairomm.h>
#include <exception>
#include <iostream>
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

    auto width  = captured_texture->get_width();
    auto height = captured_texture->get_height();

    if ((width <= 0) || (height <= 0))
    {
        return {};
    }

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

    int w = std::max(1, static_cast<int>(width * scale));
    int h = std::max(1, static_cast<int>(height * scale));

    try {
        const auto format =
            static_cast<Gdk::MemoryFormat>(GDK_MEMORY_DEFAULT);

        auto source = Cairo::ImageSurface::create(
            Cairo::Surface::Format::ARGB32, width, height);

        source->flush();

        Gdk::TextureDownloader downloader(captured_texture);
        downloader.set_format(format);
        downloader.download_into(
            source->get_data(), source->get_stride());

        source->mark_dirty();

        auto scaled = source;

        if ((w != width) || (h != height))
        {
            scaled = Cairo::ImageSurface::create(
                Cairo::Surface::Format::ARGB32, w, h);

            auto cr = Cairo::Context::create(scaled);

            cr->scale(
                static_cast<double>(w) / width,
                static_cast<double>(h) / height);

            auto pattern = Cairo::SurfacePattern::create(source);
            pattern->set_filter(Cairo::SurfacePattern::Filter::GOOD);
            pattern->set_extend(Cairo::Pattern::Extend::PAD);

            cr->set_operator(Cairo::Context::Operator::SOURCE);
            cr->set_source(pattern);
            cr->paint();
        }

        scaled->flush();

        auto bytes = Glib::Bytes::create(
            scaled->get_data(),
            static_cast<size_t>(scaled->get_stride()) * h);

        auto texture_builder = Gdk::MemoryTextureBuilder::create();
        texture_builder->set_bytes(bytes);
        texture_builder->set_width(w);
        texture_builder->set_height(h);
        texture_builder->set_stride(scaled->get_stride());
        texture_builder->set_format(format);

        return texture_builder->build();
    } catch (const Glib::Error& error)
    {
        std::cerr << error.what() << std::endl;
    } catch (const std::exception& error)
    {
        std::cerr << error.what() << std::endl;
    }

    return {};
}
