// SPDX-License-Identifier: MIT
// Image view mode.
// Copyright (C) 2020 Artem Senichev <artemsen@gmail.com>

#include "viewer.hpp"

#include "application.hpp"
#include "defaults.hpp"
#include "formatfactory.hpp"
#include "log.hpp"
#include "render.hpp"
#include "resources.hpp"
#include "text.hpp"

#include <cmath>
#include <format>
#include <utility>

/** Max scale factor. */
constexpr double MAX_SCALE = 100.0;

namespace {

/** Get total size of the image pixmaps. */
size_t image_memory(const ImagePtr& image)
{
    size_t size = 0;
    for (const auto& frame : image->frames) {
        size += frame.pm.stride() * frame.pm.height();
    }
    return size;
}

} // anonymous namespace

Viewer& Viewer::self()
{
    static Viewer singleton;
    return singleton;
}

Viewer::Viewer()
    : imagelist_loop(Defaults::viewer::imagelist_loop)
    , auto_pos(Defaults::viewer::auto_pos)
    , default_scale(Defaults::viewer::scale)
    , default_pos(Defaults::viewer::position)
    , window_bkg(Defaults::viewer::window_bkg)
    , tr_chessboard(Defaults::viewer::tr_chessboard)
    , tr_cbsize(Defaults::viewer::tr_cbsize)
    , tr_cbcolor { Defaults::viewer::tr_cbcolor0,
                   Defaults::viewer::tr_cbcolor1, }
    , tr_bgcolor(Defaults::viewer::tr_bgcolor)
    , animation(Defaults::viewer::animation)
    , focus_radius(Defaults::viewer::focus_radius)
    , focus_factor(Defaults::viewer::focus_factor)
{
    image_pool.preload.capacity = Defaults::viewer::preload;
    image_pool.preload.memory_limit = Defaults::viewer::cache_memory;
    image_pool.history.capacity = Defaults::viewer::history;
    image_pool.history.memory_limit = Defaults::viewer::cache_memory;

    mark_color = Defaults::viewer::mark_color;
    pinch_factor = Defaults::viewer::pinch_factor;

    text_scheme[static_cast<size_t>(Text::TopLeft)].assign(
        Defaults::viewer::text_scheme_tl.begin(),
        Defaults::viewer::text_scheme_tl.end());
    text_scheme[static_cast<size_t>(Text::TopRight)].assign(
        Defaults::viewer::text_scheme_tr.begin(),
        Defaults::viewer::text_scheme_tr.end());
    text_scheme[static_cast<size_t>(Text::BottomLeft)].assign(
        Defaults::viewer::text_scheme_bl.begin(),
        Defaults::viewer::text_scheme_bl.end());

    Defaults::viewer::bind_inputs(this);
}

bool Viewer::open(const ImageList::Dir dir)
{
    ImageList& il = ImageList::self();

    ImageEntryPtr next;
    if (image) {
        next = il.get(image->entry, dir);
    } else {
        next = il.get(nullptr, ImageList::Dir::First);
    }

    const bool forward = dir != ImageList::Dir::First &&
        dir != ImageList::Dir::Prev && dir != ImageList::Dir::PrevParent;

    while (true) {
        if (!next && imagelist_loop) {
            // reshuffle random on new loop
            if (il.get_order() == ImageList::Order::Random) {
                il.set_order(ImageList::Order::Random);
            }

            // start new loop
            next =
                il.get(nullptr,
                       forward ? ImageList::Dir::First : ImageList::Dir::Last);

            // avoid opening the same image in random mode
            if (next && image && next == image->entry &&
                il.get_order() == ImageList::Order::Random) {
                next = il.get(next, ImageList::Dir::Next);
            }
        }

        if (image && next == image->entry) {
            next = nullptr;
            break; // same image
        }
        if (!next || set_current(next)) {
            break;
        }

        const ImageEntryPtr remove = next;
        next =
            il.get(next, forward ? ImageList::Dir::Next : ImageList::Dir::Prev);
        il.remove(remove);
    }

    return !!next;
}

bool Viewer::reload()
{
    bool reloaded = false;
    const ImageEntryPtr entry = image ? image->entry : nullptr;

    if (entry && !entry->removed) {
        reloaded = set_current(entry);
    }
    if (!reloaded) {
        reloaded = open(ImageList::Dir::Next) || open(ImageList::Dir::Prev);
        if (entry && reloaded) {
            // remove entry from cache in reloading mode
            const std::scoped_lock lock(image_pool.mutex);
            image_pool.history.get(entry);
        }
    }
    if (!reloaded) {
        set_image(nullptr);
    }

    return reloaded;
}

void Viewer::export_frame(const std::filesystem::path& path) const
{
    if (image) {
        const Pixmap& pm = image->frames[frame_index].pm;
        if (!FormatFactory::save(pm, {}, path)) {
            Text::self().set_status("Failed to export image");
        }
    }
}

void Viewer::set_scale(const Scale sc)
{
    if (!image) {
        return;
    }

    const Pixmap& pm = image->frames[frame_index].pm;
    const double ratio_w = static_cast<double>(window_size.width) / pm.width();
    const double ratio_h =
        static_cast<double>(window_size.height) / pm.height();

    double abs_sc = 1.0;
    switch (sc) {
        case Scale::Keep:
        case Scale::Optimal:
            abs_sc = std::min({ 1.0, ratio_w, ratio_h });
            break;
        case Scale::FitWindow:
            abs_sc = std::min(ratio_w, ratio_h);
            break;
        case Scale::FitWidth:
            abs_sc = ratio_w;
            break;
        case Scale::FitHeight:
            abs_sc = ratio_h;
            break;
        case Scale::FillWindow:
            abs_sc = std::max(ratio_w, ratio_h);
            break;
        case Scale::RealSize:
            abs_sc = 1.0; // 100 %
            break;
    }

    set_scale(abs_sc);
}

void Viewer::set_scale(const double sc, const Point& preserve)
{
    if (!image) {
        return;
    }

    double new_scale = sc;

    // check scale limits
    const Pixmap& pm = image->frames[frame_index].pm;
    const Size scaled = static_cast<Size>(pm) * new_scale;
    if (!scaled) {
        return;
    }
    if (sc > MAX_SCALE) {
        new_scale = MAX_SCALE;
    }

    // save base point of the image
    const Point bpt(preserve ? preserve.x : window_size.width / 2,
                    preserve ? preserve.y : window_size.height / 2);
    const double pr_x = (static_cast<double>(bpt.x) - position.x) / scale;
    const double pr_y = (static_cast<double>(bpt.y) - position.y) / scale;

    // set new scale
    scale = new_scale;

    // restore center
    position.x = bpt.x - pr_x * scale;
    position.y = bpt.y - pr_y * scale;

    update_text(TextUpdate::Scale);

    fixup_position();
}

void Viewer::reset()
{
    if (image) {
        if (std::holds_alternative<Scale>(default_scale)) {
            set_scale(std::get<Scale>(default_scale));
        } else {
            set_scale(std::get<double>(default_scale));
        }
        set_position(default_pos);
    }
}

void Viewer::set_position(const Position pos)
{
    if (!image) {
        return;
    }

    const Pixmap& pm = image->frames[frame_index].pm;
    const Size scaled = static_cast<Size>(pm) * scale;

    switch (pos) {
        case Position::Center:
            position.x = window_size.width / 2 - scaled.width / 2;
            position.y = window_size.height / 2 - scaled.height / 2;
            break;
        case Position::TopCenter:
            position.x = window_size.width / 2 - scaled.width / 2;
            position.y = 0;
            break;
        case Position::BottomCenter:
            position.x = window_size.width / 2 - scaled.width / 2;
            position.y = window_size.height - scaled.height;
            break;
        case Position::LeftCenter:
            position.x = 0;
            position.y = window_size.height / 2 - scaled.height / 2;
            break;
        case Position::RightCenter:
            position.x = window_size.width - scaled.width;
            position.y = window_size.height / 2 - scaled.height / 2;
            break;
        case Position::TopLeft:
            position.x = 0;
            position.y = 0;
            break;
        case Position::TopRight:
            position.x = window_size.width - scaled.width;
            position.y = 0;
            break;
        case Position::BottomLeft:
            position.x = 0;
            position.y = window_size.height - scaled.height;
            break;
        case Position::BottomRight:
            position.x = window_size.width - scaled.width;
            position.y = window_size.height - scaled.height;
            break;
    }

    Application::redraw();
}

void Viewer::set_position(const Point& pos)
{
    if (image && pos != position) {
        position = pos;
        fixup_position();
    }
}

void Viewer::flip_vertical()
{
    if (image) {
        image->flip_vertical();
        Application::redraw();
    }
}

void Viewer::flip_horizontal()
{
    if (image) {
        image->flip_horizontal();
        Application::redraw();
    }
}

void Viewer::rotate(const size_t angle)
{
    assert(angle == 90 || angle == 180 || angle == 270);

    if (image) {
        image->rotate(angle);

        const Pixmap& pm = image->frames[frame_index].pm;
        const ssize_t diff = static_cast<ssize_t>(pm.width()) -
            static_cast<ssize_t>(pm.height());
        const ssize_t shift = (scale * diff) / 2;
        position.x -= shift;
        position.y += shift;

        update_text(TextUpdate::Frame);

        fixup_position();
    }
}

void Viewer::enable_animation(const bool enable)
{
    if (image) {
        const size_t duration = image->frames[frame_index].duration;
        animation = enable && image->frames.size() > 1 && duration;
        animation_timer.reset(enable ? duration : 0, 0);
    }
}

void Viewer::set_window_background(const argb_t& color)
{
    window_bkg = color;
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_window_background(const Background mode)
{
    window_bkg = mode;
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_image_background(const argb_t& color)
{
    tr_chessboard = false;
    tr_bgcolor = color;
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_image_chessboard(const size_t size, const argb_t& color1,
                                  const argb_t& color2)
{
    tr_chessboard = true;
    tr_cbsize = size;
    tr_cbcolor[0] = color1;
    tr_cbcolor[1] = color2;
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_focus_radius(const size_t radius)
{
    focus_radius =
        std::clamp(radius, static_cast<size_t>(0), static_cast<size_t>(1000));
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_focus_factor(const double factor)
{
    focus_factor = std::clamp(factor, 0.0, 1.0);
    if (is_active()) {
        Application::redraw();
    }
}

void Viewer::set_preload_limit(const size_t size)
{
    image_pool.preload.capacity = size;
}

void Viewer::set_history_limit(const size_t size)
{
    image_pool.history.capacity = size;
}

void Viewer::set_cache_memory(const size_t size)
{
    image_pool.preload.memory_limit = size;
    image_pool.history.memory_limit = size;
}

void Viewer::bind_image_drag(const InputMouse& input)
{
    drag = input;
    bind_input(drag, [] {
        Application::get_ui()->set_cursor(Ui::CursorShape::Drag);
    });
}

// void Viewer::set_focus(const bool enable)
// {
//     focus = enable;
//     if (is_active()) {
//         Application::redraw();
//     }
// }

void Viewer::initialize()
{
    Application::self().add_fdpoll(animation_timer, [this] {
        if (!image) {
            animation_timer.reset(0, 0); // the last image has gone, stop timer
            return;
        }
        size_t index = frame_index + 1;
        if (index >= image->frames.size()) {
            index = 0;
        }
        set_frame(index);
        enable_animation(true);
    });
}

void Viewer::activate(const ImageEntryPtr& entry, const Size& wnd)
{
    AppMode::activate(entry, wnd);

    window_size = wnd;

    if (entry && image && image->entry == entry && !entry->removed) {
        set_image(image); // reinit state without reloading image
    } else if (!entry ||
               (!set_current(entry) && !open(ImageList::Dir::First))) {
        set_image(nullptr);
    }
}

void Viewer::deactivate()
{
    preloader_stop();
    enable_animation(false);

    // restore cursor and content type
    Ui* ui = Application::get_ui();
    ui->set_ctype(Ui::ContentType::Static);
    ui->set_cursor(Ui::CursorShape::Default);
}

ImageEntryPtr Viewer::get_current()
{
    return image ? image->entry : nullptr;
}

bool Viewer::set_current(const ImageEntryPtr& entry)
{
    assert(entry && !entry->removed);

    ImagePtr new_image = nullptr;

    if (image && image->entry == entry) {
        // remove entry from cache in reloading mode
        const std::scoped_lock lock(image_pool.mutex);
        image_pool.history.get(entry);
        image_pool.preload.get(entry);
    } else {
        // get file from history/preload cache
        const std::scoped_lock lock(image_pool.mutex);
        new_image = image_pool.preload.get(entry);
        if (new_image) {
            Log::verbose("Got image {} from preloading cache",
                         entry->path.filename().string());
        } else {
            new_image = image_pool.history.get(entry);
            if (new_image) {
                Log::verbose("Got image {} from history cache",
                             entry->path.filename().string());
            }
        }
    }

    if (!new_image) {
        new_image = FormatFactory::self().load(entry);
    }
    if (new_image) {
        set_image(new_image);
    }

    return !!new_image;
}

void Viewer::window_resize(const Size& wnd)
{
    window_size = wnd;
    if (image) {
        if (std::holds_alternative<Scale>(default_scale) &&
            std::get<Scale>(default_scale) == Scale::Keep) {
            fixup_position();
        } else {
            reset();
        }
    }
}

void Viewer::window_redraw(Pixmap& wnd)
{
    if (!image) {
        const argb_t* bkg = std::get_if<argb_t>(&window_bkg);
        draw_empty(wnd, bkg ? *bkg : Defaults::viewer::window_bkg);
        return;
    }

    const Pixmap& pm = image->frames[frame_index].pm;
    const Rectangle imgr = { position, static_cast<Size>(pm) * scale };

    // clear image background
    if (pm.format() == Pixmap::ARGB) {
        if (tr_chessboard) {
            wnd.grid(imgr, tr_cbsize, tr_cbcolor[0], tr_cbcolor[1]);
        } else {
            wnd.fill(imgr, tr_bgcolor);
        }
    }

    // put image on window surface
    image->draw(frame_index, wnd, scale, position.x, position.y);

    // fill window background
    if (std::holds_alternative<argb_t>(window_bkg)) {
        Render::self().fill_inverse(wnd, imgr, std::get<argb_t>(window_bkg));
    } else {
        switch (std::get<Background>(window_bkg)) {
            case Background::Mirror:
                Render::self().mirror_background(wnd, imgr);
                break;
            case Background::Extend:
                Render::self().extend_background(wnd, imgr);
                break;
            case Background::Auto:
                if (imgr.width > imgr.height) {
                    Render::self().mirror_background(wnd, imgr);
                } else {
                    Render::self().extend_background(wnd, imgr);
                }
                break;
        }
    }

    // mark icon
    if (image->entry->mark) {
        const ssize_t margin = 10;
        const ssize_t x = static_cast<ssize_t>(wnd.width()) -
            static_cast<ssize_t>(Resource::mark.width()) - margin;
        const ssize_t y = static_cast<ssize_t>(wnd.height()) -
            static_cast<ssize_t>(Resource::mark.height()) - margin;
        wnd.mask(Resource::mark, { .x = x, .y = y }, mark_color);
    }

    // focus mode: dim everything except a circle around the pointer
    if (focus_radius) {
        const Point pointer = Application::get_ui()->get_mouse();
        if (pointer) {
            Render::self().dim_outside(wnd, pointer, focus_radius,
                                       focus_factor);
        }
    }
}

void Viewer::handle_mmove(const InputMouse& input, const Point& pos,
                          const Point& delta)
{
    Point new_pos = position;

    if (auto_pos == AutoPos::Follow) {
        const Pixmap& pm = image->frames[frame_index].pm;
        const Size scaled = static_cast<Size>(pm) * scale;

        // pointer on window (relative position)
        double pt_x = static_cast<double>(pos.x) / window_size.width;
        double pt_y = static_cast<double>(pos.y) / window_size.height;
        constexpr double margin = 0.05; // margin 5%
        pt_x = pt_x * (margin * 2 + 1) - margin;
        pt_y = pt_y * (margin * 2 + 1) - margin;

        // change position
        if (scaled.width > window_size.width) {
            new_pos.x = -pt_x * (scaled.width - window_size.width);
        }
        if (scaled.height > window_size.height) {
            new_pos.y = -pt_y * (scaled.height - window_size.height);
        }
    } else if (drag && drag == input) {
        new_pos += delta;
    }

    set_position(new_pos);

    if (focus_radius) {
        // force redraw even if image position was not changed
        Application::redraw();
    }
}

void Viewer::handle_pinch(const double scale_delta)
{
    set_scale(scale + scale_delta * scale * pinch_factor);
}

void Viewer::handle_imagelist(const ImageListEvent event,
                              const std::vector<ImageEntryPtr>& entries)
{
    AppMode::handle_imagelist(event, entries);

    if (event == ImageListEvent::Modify || event == ImageListEvent::Remove) {
        // remove entries from cache
        const std::scoped_lock lock(image_pool.mutex);
        for (const auto& entry : entries) {
            image_pool.history.get(entry);
            image_pool.preload.get(entry);
        }
    }

    switch (event) {
        case ImageListEvent::Create:
            if (image) {
                preloader_start();
            } else {
                open(ImageList::Dir::First);
            }
            break;
        case ImageListEvent::Modify:
            if (image) {
                for (const auto& entry : entries) {
                    if (entry == image->entry) {
                        reload();
                        break;
                    }
                }
            }
            break;
        case ImageListEvent::Remove:
            if (image && image->entry->removed) {
                reload();
            }
            break;
    }
}

void Viewer::set_image(const ImagePtr& img)
{
    if (image && image != img) {
        // put current image to history
        const std::scoped_lock lock(image_pool.mutex);
        image_pool.history.put(image);
    }

    image = img;
    frame_index = 0;

    if (!image) {
        animation_timer.reset(0, 0); // no frames left to animate
        switch_current();
        return;
    }

    const Pixmap& pm = image->frames[0].pm;

    const bool is_animation =
        image->frames.size() > 1 && image->frames[0].duration;

    // set content type
    Ui* ui = Application::get_ui();
    ui->set_ctype(is_animation ? Ui::ContentType::Animation
                               : Ui::ContentType::Static);

    if (std::holds_alternative<Scale>(default_scale) &&
        std::get<Scale>(default_scale) == Scale::Keep && previmg) {
        // handle "keep scale" mode
        const ssize_t diff_w = static_cast<ssize_t>(previmg.width) -
            static_cast<ssize_t>(pm.width());
        const ssize_t diff_h = static_cast<ssize_t>(previmg.height) -
            static_cast<ssize_t>(pm.height());
        position.x += std::floor(scale * diff_w) / 2.0;
        position.y += std::floor(scale * diff_h) / 2.0;
        fixup_position();
    } else {
        if (std::holds_alternative<Scale>(default_scale)) {
            set_scale(std::get<Scale>(default_scale));
        } else {
            set_scale(std::get<double>(default_scale));
        }

        set_position(default_pos);
    }

    previmg = pm;

    enable_animation(is_animation);

    preloader_start();

    switch_current();
    update_text(TextUpdate::All);
}

void Viewer::set_frame(const size_t index)
{
    assert(is_active());

    if (image && index < image->frames.size()) {
        frame_index = index;
        update_text(TextUpdate::Frame);
        Application::redraw();
    }
}

void Viewer::update_text(const TextUpdate what) const
{
    assert(image);

    Text& text = Text::self();

    if (what == TextUpdate::All) {
        text.reset(image);
    }

    if (what == TextUpdate::All || what == TextUpdate::Frame) {
        const Pixmap& pm = image->frames[frame_index].pm;
        text.set_field(Text::FIELD_FRAME_INDEX,
                       std::to_wstring(frame_index + 1));
        text.set_field(Text::FIELD_FRAME_WIDTH, std::to_wstring(pm.width()));
        text.set_field(Text::FIELD_FRAME_HEIGHT, std::to_wstring(pm.height()));
    }

    if (what == TextUpdate::All || what == TextUpdate::Scale) {
        std::wstring tscale;
        if (scale >= 0.1) {
            tscale = std::format(L"{}%", static_cast<size_t>(scale * 100));
        } else {
            tscale = std::format(L"{:.02}%", scale * 100);
        }
        text.set_field(Text::FIELD_SCALE, tscale);
    }

    text.update();
}

ssize_t Viewer::fixup_position(const ssize_t pos, const size_t sz,
                               const size_t max_pos)
{
    ssize_t fixed = pos;

    if (sz <= max_pos) {
        // entire size fits, center it
        fixed = max_pos / 2 - sz / 2;
    } else {
        // prevent going outside the max position
        const ssize_t out_pos = fixed + sz;
        if (fixed > 0 && std::cmp_greater(out_pos, max_pos)) {
            fixed = 0;
        }
        if (pos < 0 && std::cmp_less(out_pos, max_pos)) {
            fixed = max_pos - sz;
        }
    }

    return fixed;
}

void Viewer::fixup_position()
{
    assert(image);

    const Pixmap& pm = image->frames[frame_index].pm;
    const Size scaled = static_cast<Size>(pm) * scale;

    if (auto_pos == AutoPos::Free) {
        // don't let image to be far out of window
        if (position.x + static_cast<ssize_t>(scaled.width) < 0) {
            position.x = -static_cast<ssize_t>(scaled.width);
        }
        if (std::cmp_greater(position.x, window_size.width)) {
            position.x = window_size.width;
        }
        if (position.y + static_cast<ssize_t>(scaled.height) < 0) {
            position.y = -static_cast<ssize_t>(scaled.height);
        }
        if (std::cmp_greater(position.y, window_size.height)) {
            position.y = window_size.height;
        }
    } else {
        position.x =
            fixup_position(position.x, scaled.width, window_size.width);
        position.y =
            fixup_position(position.y, scaled.height, window_size.height);
    }

    Application::redraw();
}

void Viewer::preloader_work()
{
    assert(image);

    ImageList& il = ImageList::self();
    ImagePtr current_image = image;
    ImageEntryPtr last_entry = image->entry;
    size_t counter = 0;

    while (!image_pool.stop && counter < image_pool.preload.capacity) {
        if (!image) {
            break; // no current image in viewer
        }
        if (current_image != image) {
            // current image has changed, restart preloading
            current_image = image;
            last_entry = image->entry;
            counter = 0;
        }

        ImageEntryPtr next_entry = il.get(last_entry, ImageList::Dir::Next);
        if (!next_entry && imagelist_loop) {
            next_entry = il.get(nullptr, ImageList::Dir::First);
        }
        if (!next_entry || next_entry == last_entry) {
            // no more images to preload
            const std::scoped_lock lock(image_pool.mutex);
            image_pool.preload.trim(counter);
            break;
        }

        ImagePtr next_image = nullptr;

        // get existing image form history/preload cache
        {
            const std::scoped_lock lock(image_pool.mutex);
            next_image = image_pool.preload.get(next_entry);
            if (!next_image) {
                next_image = image_pool.history.get(next_entry);
            }
        }

        // load image
        if (!next_image) {
            next_image = FormatFactory::self().load(next_entry);
        }

        if (!next_image) {
            il.remove(next_entry);
        } else {
            Log::verbose("Put image {} to cache",
                         next_entry->path.filename().string());
            const std::scoped_lock lock(image_pool.mutex);
            image_pool.preload.put(next_image);
            last_entry = next_image->entry;
            ++counter;
        }
    }

    image_pool.stop = true;
}

void Viewer::preloader_start()
{
    if (image_pool.thread.joinable()) {
        if (image_pool.stop) {
            image_pool.thread.join();
        } else {
            return; // already in progress
        }
    }
    image_pool.stop = false;
    image_pool.thread = std::thread(&Viewer::preloader_work, this);
}

void Viewer::preloader_stop()
{
    if (image_pool.thread.joinable()) {
        image_pool.stop = true;
        image_pool.thread.join();
    }
}

void Viewer::Cache::trim(const size_t size)
{
    // Only shrink: the main thread can take images out of the cache while the
    // preloader works, and resize() would fill the gap with empty pointers.
    if (cache.size() > size) {
        cache.resize(size);
    }
}

void Viewer::Cache::put(const ImagePtr& image)
{
    if (!capacity) {
        return;
    }

    const size_t pixmaps = image_memory(image);
    if (memory_limit && pixmaps > memory_limit) {
        return; // the image alone exceeds the budget
    }

    size_t used = 0;
    for (const auto& it : cache) {
        used += image_memory(it);
    }

    while (!cache.empty() &&
           (cache.size() >= capacity ||
            (memory_limit && used + pixmaps > memory_limit))) {
        used -= image_memory(cache.back());
        cache.pop_back();
    }

    cache.push_front(image);
}

ImagePtr Viewer::Cache::get(const ImageEntryPtr& entry)
{
    const auto it = std::find_if(cache.begin(), cache.end(),
                                 [&entry](const ImagePtr& image) {
                                     return image->entry == entry;
                                 });
    if (it == cache.end()) {
        return nullptr;
    }
    ImagePtr image = *it;
    cache.erase(it);
    return image;
}
