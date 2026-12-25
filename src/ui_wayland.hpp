// SPDX-License-Identifier: MIT
// Wayland based user interface.
// Copyright (C) 2020 Artem Senichev <artemsen@gmail.com>

#pragma once

#include "fdevent.hpp"
#include "input.hpp"
#include "ui.hpp"
#include "xkb.hpp"

#include <content-type-v1-client-protocol.h>
#include <cursor-shape-v1-client-protocol.h>
#include <ext-idle-notify-v1-client-protocol.h>
#include <fractional-scale-v1-client-protocol.h>
#include <pointer-gestures-unstable-v1-client-protocol.h>
#include <viewporter-client-protocol.h>
#include <xdg-decoration-unstable-v1-client-protocol.h>
#include <xdg-shell-client-protocol.h>

#include <atomic>
#include <cassert>
#include <mutex>
#include <thread>

/** Generic Wayland object. */
template <typename T> struct WaylandObject {
public:
    using fn_destroy = void (*)(T*);

    WaylandObject(fn_destroy fn)
        : destroy(fn)
    {
    }

    ~WaylandObject() { free(); }

    operator T*() const { return ptr; };

    void free()
    {
        if (ptr) {
            destroy(ptr);
            ptr = nullptr;
        }
    }

    fn_destroy destroy;
    T* ptr = nullptr;
};

/** Wayland display object wrapper. */
struct WaylandDisplay : public WaylandObject<wl_display> {
    WaylandDisplay()
        : WaylandObject(wl_display_disconnect)
    {
    }

    WaylandDisplay& operator=(wl_display* object)
    {
        assert(!ptr);
        ptr = object;
        return *this;
    };
};

// NOLINTBEGIN(bugprone-macro-parentheses)
/** Macro to declare wayland object with RAII. */
#define WLOBJ_DECLARE(T)                                                    \
    struct WaylandObject##T : public WaylandObject<T> {                     \
        WaylandObject##T()                                                  \
            : WaylandObject(T##_destroy)                                    \
        {                                                                   \
        }                                                                   \
                                                                            \
        WaylandObject##T& operator=(T* object)                              \
        {                                                                   \
            assert(!ptr);                                                   \
            ptr = object;                                                   \
            return *this;                                                   \
        }                                                                   \
                                                                            \
        void bind(wl_registry* registry, uint32_t name, uint32_t version)   \
        {                                                                   \
            assert(!ptr);                                                   \
            ptr = reinterpret_cast<T*>(                                     \
                wl_registry_bind(registry, name, &T##_interface, version)); \
        }                                                                   \
    }
// NOLINTEND(bugprone-macro-parentheses)

/** Wayland window buffer. */
struct WaylandBuffer {
    ~WaylandBuffer();

    /**
     * Reallocate buffer.
     * @param shm wayland shared memory handle
     * @param width,height buffer size in pixels
     * @return true if buffer was allocated
     */
    bool realloc(struct wl_shm* shm, size_t width, size_t height);

    /**
     * Lock and get pixmap of the buffer.
     * @param shm wayland shared memory handle
     * @param width,height required window size in pixels
     * @return pixmap or nullptr if not yet initialized
     */
    Pixmap* lock(struct wl_shm* shm, size_t width, size_t height);

    /**
     * Unlock and wait rendering to finish.
     */
    void unlock();

    /**
     * Notify about finishing draw.
     */
    void draw_complete();

    /**
     * Get buffer width.
     * @return buffer width in pixels
     */
    [[nodiscard]] size_t width() const { return pm.width(); }

    /**
     * Get buffer height.
     * @return buffer height in pixels
     */
    [[nodiscard]] size_t height() const { return pm.height(); }

    /**
     * Attach the current buffer to the surface and commit it.
     * Runs on the UI thread; the buffer mutex is held for the whole operation
     * so that the render thread cannot destroy the buffer (lazy resize) while
     * we are attaching it.
     * @param surface target wayland surface
     */
    void flush(struct wl_surface* surface);

private:
    /**
     * Destroy buffers.
     */
    void destroy();

    /**
     * (Re)allocate the buffer to the given size.
     * The caller must hold the buffer mutex.
     * @param shm wayland shared memory handle
     * @param width,height buffer size in pixels
     * @return true if buffer was allocated
     */
    bool alloc_locked(struct wl_shm* shm, size_t width, size_t height);

private:
    std::atomic<bool> drawn = true; ///< Frame draw complete flag
    std::mutex mutex;               ///< Buffer lock
    wl_buffer* buffer = nullptr;    ///< Wayland buffer
    Pixmap pm;                      ///< Pixmap attached to the buffer
    bool empty = true;              ///< Nothing is drawn in the buffer yet
};

/** Wayland based user interface. */
class UiWayland : public Ui {
public:
    friend class WaylandHandler;

    /**
     * Initialize Wayland UI.
     * @param app_id application id
     * @return true on success
     */
    bool initialize(const std::string& app_id);

    // Implementation of UI generic interface
    void run() override;
    void stop() override;
    void set_title(const char* title) override;
    void set_cursor(CursorShape shape) override;
    void set_ctype(ContentType type) override;
    void set_fullscreen(const bool enable) override;
    [[nodiscard]] bool get_fullscreen() const override;
    Size get_window_size() override;
    void set_window_size(const Size& size) override;
    Point get_mouse() override;
    Pixmap* lock_surface() override;
    void commit_surface() override;

private:
    // Fractional scale denominator (Wayland constant)
    static constexpr const size_t FRACTION_SCALE_DEN = 120;

    std::thread thread;  ///< Wayland event handler thread
    FdEvent stop_event;  ///< Stop signaling event
    FdEvent flush_event; ///< Flush buffer event

    /** Wayland objects. */
    struct WaylandObjects {
        WaylandDisplay display;
        WLOBJ_DECLARE(wl_registry) registry;
        WLOBJ_DECLARE(wl_compositor) compositor;
        WLOBJ_DECLARE(wl_surface) surface;
        WLOBJ_DECLARE(wl_callback) callback;
        WLOBJ_DECLARE(wl_pointer) pointer;
        WLOBJ_DECLARE(wl_keyboard) keyboard;
        WLOBJ_DECLARE(wl_seat) seat;
        WLOBJ_DECLARE(wl_shm) shm;
        WLOBJ_DECLARE(wl_data_device_manager) datadev_mgr;
        WLOBJ_DECLARE(wl_data_device) datadev;
        WLOBJ_DECLARE(wl_data_source) datasrc;
        WLOBJ_DECLARE(wl_data_offer) dataoffer;
        WLOBJ_DECLARE(xdg_wm_base) xwmbase;
        WLOBJ_DECLARE(xdg_surface) xsurface;
        WLOBJ_DECLARE(xdg_toplevel) xtoplevel;
        WLOBJ_DECLARE(wp_viewporter) viewporter;
        WLOBJ_DECLARE(wp_viewport) viewport;
        WLOBJ_DECLARE(wp_cursor_shape_manager_v1) cursor_mgr;
        WLOBJ_DECLARE(wp_content_type_manager_v1) ctype_mgr;
        WLOBJ_DECLARE(wp_content_type_v1) ctype;
        WLOBJ_DECLARE(wp_fractional_scale_manager_v1) scale_mgr;
        WLOBJ_DECLARE(wp_fractional_scale_v1) scale;
        WLOBJ_DECLARE(zwp_pointer_gestures_v1) gestures_mgr;
        WLOBJ_DECLARE(zwp_pointer_gesture_pinch_v1) gestures_pinch;
        WLOBJ_DECLARE(zxdg_decoration_manager_v1) decor_mgr;
        WLOBJ_DECLARE(zxdg_toplevel_decoration_v1) decor;
        WLOBJ_DECLARE(ext_idle_notifier_v1) idle_mgr;
        WLOBJ_DECLARE(ext_idle_notification_v1) idle;
    } wl;

    WaylandBuffer wnd_buffer; ///< Window buffer
    short flush_poll = 0;     ///< Poll mask for flush event, 0 until configured

    uint32_t scale = FRACTION_SCALE_DEN; ///< Window scale factor (WL format)

    Xkb xkb; ///< X keyboard extension

    uint32_t pointer_serial; ///< Current mouse serial from pointer enter
    CursorShape pointer_shape =
        Ui::CursorShape::Default; ///< Current mouse pointer shape
    InputMouse::mouse_btn_t mouse_buttons =
        InputMouse::NONE; ///< Currently pressed mouse buttons
    Point mouse_pos;      ///< Mouse coordinates

    bool scroll_hires = false; ///< Scroll mode (hires/lores)
    double scroll_v = 0;       ///< Pending vertical scroll
    double scroll_h = 0;       ///< Pending horizontal scroll

    double pinch_scale; ///< Last pinch scale

public:
    InputMouse dnd;       ///< Mouse and key modifiers used for drag-and-drop
    bool decoration;      ///< Flag to use server side decoration
    bool fullscreen;      ///< Full screen mode
    int32_t width;        ///< Window width
    int32_t height;       ///< Window height
    uint32_t cursor_hide; ///< Timeout to hide cursor, 3 sec
};
