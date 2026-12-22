// SPDX-License-Identifier: MIT
// Integration with Wayland compositors (Sway, Hyprland and Umbriel only).
// Copyright (C) 2025 Artem Senichev <artemsen@gmail.com>

#include "compositor.hpp"

#include "log.hpp"

#include <json/json.hpp>

#include <sys/socket.h>
#include <sys/un.h>

#include <cstring>
#include <format>

using nlohmann::json;

namespace {

/** UNIX socket wrapper for IPC communication. */
class UnixSocket {
public:
    /**
     * Destructor: close UNIX socket.
     */
    ~UnixSocket()
    {
        if (fd != -1) {
            close(fd);
        }
    }

    /**
     * Check if socket opened.
     * @return true if socket opened.
     */
    operator bool() const { return fd != -1; }

    /**
     * Connect to UNIX socket.
     * @param path path to the socket file
     * @return true if connection established
     */
    bool connect(const char* path)
    {
        struct sockaddr_un sa = {};

        const size_t len = path ? strlen(path) + 1 : 0;
        if (len == 0 || len > sizeof(sa.sun_path)) {
            Log::error("Invalid IPC socket path {}", path);
            return false;
        }

        sa.sun_family = AF_UNIX;
        memcpy(sa.sun_path, path, len);

        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd == -1) {
            Log::error(errno, "Failed to open IPC socket {}", path);
            return false;
        }

        if (::connect(fd, reinterpret_cast<struct sockaddr*>(&sa),
                      sizeof(sa)) == -1) {
            Log::error(errno, "Failed to connect IPC socket {}", path);
            close(fd);
            fd = -1;
            return false;
        }

        return true;
    }

    /**
     * Read data from socket connection.
     * @param buffer buffer for destination data
     * @param size max number of bytes to read
     * @return number of bytes read
     */
    size_t read(void* buffer, size_t size) const
    {
        assert(fd != -1);

        size_t read_bytes = 0;

        while (read_bytes < size) {
            void* dst = reinterpret_cast<uint8_t*>(buffer) + read_bytes;
            const ssize_t rc = recv(fd, dst, size - read_bytes, 0);
            if (rc == 0) {
                break;
            }
            if (rc == -1) {
                Log::error(errno, "Unable to read IPC socket");
                break;
            }
            read_bytes += rc;
        }

        return read_bytes;
    }

    /**
     * Write data to the socket.
     * @param buf buffer of data to send
     * @param len number of bytes to write
     * @return true if operation completed successfully
     */
    bool write(const void* buf, size_t len) const
    {
        assert(fd != -1);

        while (len) {
            const ssize_t written = ::write(fd, buf, len);
            if (written == -1) {
                Log::error(errno, "Unable to write IPC socket");
                return false;
            }
            len -= written;
            buf = reinterpret_cast<const uint8_t*>(buf) + written;
        }
        return true;
    }

private:
    int fd = -1;
};

/* Sway compositor. */
class SwayIpc : public UnixSocket {
public:
    /**
     * Check if Sway IPC available.
     * @return true if IPC available
     */
    static bool available()
    {
        const char* sock_path = getenv(ipc_env_path);
        return sock_path && *sock_path && UnixSocket().connect(sock_path);
    }

    /**
     * Get currently focused window position and size.
     * @return currently focused window geometry
     */
    static Rectangle get_focus()
    {
        const SwayIpc ipc;
        if (!ipc) {
            return {};
        }

        Rectangle wnd;

        const json response = ipc.request(GetTree, {});
        const json focus = ipc.find_focused(response);

        if (focus.contains("rect") && focus.contains("window_rect")) {
            const Rectangle rect = SwayIpc::get_rect(focus["rect"]);
            const Rectangle wrect = SwayIpc::get_rect(focus["window_rect"]);
            if (rect && wrect) {
                wnd = rect;
                wnd.x += wrect.x;
                wnd.y += wrect.y;

                // consider borders in non-fullscreen mode
                if (focus.contains("fullscreen_mode") &&
                    focus.contains("current_border_width") &&
                    focus["fullscreen_mode"].get<int>() == 0) {
                    const size_t border =
                        focus["current_border_width"].get<size_t>();
                    wnd.width -= border * 2;
                    wnd.height -= border * 2;
                }
            }
        }

        return wnd;
    }

    /**
     * Set rules to create overlay window.
     * @param wnd geometry of app's window
     * @return true if operation completed successfully
     */
    static bool set_overlay(const Rectangle& wnd)
    {
        if (!wnd.position_valid()) {
            return false;
        }

        const SwayIpc ipc;
        if (!ipc) {
            return false;
        }

        const std::string rules[] = {
            std::format("for_window [pid={}] floating enable", getpid()),
            std::format("for_window [pid={}] move absolute position {} {}",
                        getpid(), wnd.x, wnd.y),
        };
        for (const auto& it : rules) {
            std::ignore = ipc.request(RunCommand, it);
        }

        return true;
    }

private:
    /** Sway IPC env variable name. */
    static constexpr const char* ipc_env_path = "SWAYSOCK";

    /** Sway IPC magic header value. */
    static constexpr const uint8_t ipc_magic[] = {
        'i', '3', '-', 'i', 'p', 'c',
    };

    /** Sway IPC message type. */
    enum IpcType : uint8_t {
        RunCommand = 0,
        GetTree = 4,
    };

    /** Sway IPC message header. */
    struct __attribute__((__packed__)) IpcHeader {
        uint8_t magic[sizeof(ipc_magic)];
        uint32_t payload_sz;
        uint32_t type;
    };

    /** Constructor: connect to IPC. */
    SwayIpc()
    {
        const char* sock_path = getenv(ipc_env_path);
        if (sock_path && *sock_path) {
            connect(sock_path);
        }
    }

    /**
     * Sway IPC message exchange.
     * @param type message type
     * @param payload payload data
     * @return response as JSON object
     */
    [[nodiscard]] json request(IpcType mt, const std::string& payload) const
    {
        IpcHeader header;
        std::memcpy(header.magic, ipc_magic, sizeof(ipc_magic));
        header.type = mt;
        header.payload_sz = payload.length();

        std::vector<uint8_t> message;
        message.reserve(sizeof(IpcHeader) + payload.length());
        message.insert(message.end(), reinterpret_cast<const uint8_t*>(&header),
                       reinterpret_cast<const uint8_t*>(&header) +
                           sizeof(header));
        if (!payload.empty()) {
            message.insert(message.end(), payload.data(),
                           payload.data() + payload.length());
        }

        // message exchange: send request and get response header
        if (!write(message.data(), message.size()) ||
            !read(&header, sizeof(header))) {
            return {};
        }

        // get response payload
        message.resize(header.payload_sz);
        if (!read(message.data(), message.size())) {
            return {};
        }

        return json::parse(message, nullptr, false);
    }

    /**
     * Get currently focused window node.
     * @param node parent JSON node
     * @return pointer to focused window node
     */
    [[nodiscard]] json find_focused(const json& node) const
    {
        if (node.contains("focused")) {
            const auto& focused = node["focused"];
            if (focused.is_boolean() && focused.get<bool>()) {
                return node;
            }
        }

        for (const char* name : { "nodes", "floating_nodes" }) {
            if (!node.contains(name)) {
                continue;
            }
            const auto& nodes = node[name];
            if (!nodes.is_array()) {
                continue;
            }
            for (const auto& subnode : nodes) {
                const auto& result = find_focused(subnode);
                if (!result.empty()) {
                    return result;
                }
            }
        }

        return {};
    }

    /**
     * Get rectangle description from json node.
     * @param node JSON node
     * @return rectangle geometry
     */
    [[nodiscard]] static Rectangle get_rect(const json& node)
    {
        Rectangle rect;

        if (node.contains("x") && node.contains("y") &&
            node.contains("width") && node.contains("height")) {
            const json& x = node["x"];
            const json& y = node["y"];
            const json& width = node["width"];
            const json& height = node["height"];
            if (x.is_number() && y.is_number() && width.is_number() &&
                height.is_number()) {
                rect.x = x.get<ssize_t>();
                rect.y = y.get<ssize_t>();
                rect.width = width.get<size_t>();
                rect.height = height.get<size_t>();
            }
        }

        return rect;
    }
};

/* Hyprland compositor. */
class HyprlandIpc {
public:
    /**
     * Check if Hyprland IPC available.
     * @return true if IPC available
     */
    static bool available()
    {
        const std::string sock_path = ipc_path();
        return !sock_path.empty() && UnixSocket().connect(sock_path.c_str());
    }

    /**
     * Get currently focused window position and size.
     * @return currently focused window geometry
     */
    static Rectangle get_focus()
    {
        Rectangle wnd;
        int monitor_id = -1;

        // get clients list
        const json clients = HyprlandIpc::request("j/clients");
        for (const auto& it : clients) {
            if (!it.contains("focusHistoryID") || !it.contains("at") ||
                !it.contains("size") || !it.contains("monitor")) {
                continue;
            }
            const json& focus_id = it["focusHistoryID"];
            if (!focus_id.is_number() || focus_id.get<size_t>() != 0) {
                continue;
            }
            const json& coords = it["at"];
            if (!coords.is_array() || coords.size() != 2 ||
                !coords.at(0).is_number() || !coords.at(1).is_number()) {
                continue;
            }
            const json& size = it["size"];
            if (!size.is_array() || size.size() != 2 ||
                !size.at(0).is_number() || !size.at(1).is_number()) {
                continue;
            }
            const json& monitor = it["monitor"];
            if (!monitor.is_number()) {
                continue;
            }
            monitor_id = monitor.get<int>();
            wnd.x = coords.at(0).get<ssize_t>();
            wnd.y = coords.at(1).get<ssize_t>();
            wnd.width = size.at(0).get<size_t>();
            wnd.height = size.at(1).get<size_t>();
            break;
        }

        if (wnd && monitor_id >= 0) {
            const Point mon_pos = get_monitor_pos(monitor_id);
            if (mon_pos) {
                wnd.x -= mon_pos.x;
                wnd.y -= mon_pos.y;
            }
        }

        return wnd;
    }

    /**
     * Set rules to create overlay window.
     * @param wnd geometry of app's window, if not valid - use parent window
     * @param app_id application id (window class)
     */
    static void set_overlay(const Rectangle& wnd, std::string& app_id)
    {
        // hyprland doesn't support "pid:" in window rules, so we have to use
        // dynamic app id
        app_id += '_';
        app_id += std::to_string(getpid());

        // construct window rule
        std::string rule = "hl.window_rule({ name = \"swayimg\", ";
        rule += std::format("match = {{ class = \"{}\" }},", app_id);
        if (wnd.position_valid()) {
            rule += std::format("move = {{ {}, {} }},", wnd.x, wnd.y);
        }
        if (wnd.size_valid()) {
            rule += std::format("size = {{ {}, {} }},", wnd.width, wnd.height);
        }
        rule += "float = true})";

        // send request
        HyprlandIpc::request(std::format("eval {}", rule));
    }

private:
    /**
     * Get monitor position.
     * @param mon_id monitor id
     * @return monitor position
     */
    static Point get_monitor_pos(const int mon_id)
    {
        const json monitors = HyprlandIpc::request("j/monitors");
        if (monitors.empty()) {
            return {};
        }
        for (const auto& it : monitors) {
            if (!it.contains("id") || !it.contains("x") || !it.contains("y")) {
                continue;
            }
            const json& id = it["id"];
            if (!id.is_number() || id.get<int>() != mon_id) {
                continue;
            }
            const json& x = it["x"];
            if (!x.is_number()) {
                continue;
            }
            const json& y = it["y"];
            if (!y.is_number()) {
                continue;
            }
            return { .x = x.get<ssize_t>(), .y = y.get<ssize_t>() };
        }
        return {};
    }

    /**
     * Get path to Hyprland IPC socket.
     * @return path to UNIX socket
     */
    static std::string ipc_path()
    {
        const char* his = getenv("HYPRLAND_INSTANCE_SIGNATURE");
        if (!his || !*his) {
            return {};
        }
        const char* xrd = getenv("XDG_RUNTIME_DIR");
        if (!xrd || !*xrd) {
            return {};
        }
        return std::format("{}/hypr/{}/.socket.sock", xrd, his);
    }

    /**
     * Hyprland IPC message exchange.
     * @param req request to send
     * @return response as JSON object
     */
    static json request(const std::string& req)
    {
        const std::string sock_path = ipc_path();
        UnixSocket ipc;
        if (!ipc.connect(sock_path.c_str())) {
            return {};
        }

        // send request
        if (!ipc.write(req.c_str(), req.length())) {
            return {};
        }

        // get response header
        std::string response;
        while (true) {
            char buf[1024];
            const size_t sz = ipc.read(buf, sizeof(buf));
            if (sz == 0) {
                break;
            }
            response.append(buf, sz);
        }

        return json::parse(response, nullptr, false);
    }
};

/* Umbriel compositor. */
class UmbrielIpc {
public:
    /**
     * Check if Umbriel IPC available.
     * @return true if IPC available
     */
    static bool available()
    {
        const char* sock_path = getenv(ipc_env_path);
        return sock_path && *sock_path && UnixSocket().connect(sock_path);
    }

    /**
     * Get currently focused window position and size.
     * Position is relative to the usable area of the window's output, the
     * same coordinate space used by "default_position" of window rules.
     * @return currently focused window geometry
     */
    static Rectangle get_focus()
    {
        const json focus = request({
            { "cmd", "focused-window" },
        });
        Rectangle wnd = get_rect(focus);
        if (!wnd) {
            return {};
        }

        if (focus.contains("output") && focus["output"].is_string()) {
            const Point origin =
                get_output_origin(focus["output"].get<std::string>());
            wnd.x -= origin.x;
            wnd.y -= origin.y;
        }

        return wnd;
    }

    /**
     * Set rules to create overlay window.
     * Umbriel window rules can't match by PID, so the app id gets a PID
     * suffix and a rule for it is appended to the runtime window rules.
     * @param wnd geometry of app's window, if not valid - use parent window
     * @param app_id application id (window class)
     */
    static void set_overlay(const Rectangle& wnd, std::string& app_id)
    {
        app_id += '_';
        app_id += std::to_string(getpid());

        // current rules: from the config file or a previous runtime override
        const json current = request({
            { "cmd",  "config-get" },
            { "args", { rule_key } },
        });
        if (!current.is_object() || !current.contains("value") ||
            !current["value"].is_array()) {
            return;
        }

        json rules = current["value"];

        // rule for this instance
        json rule = {
            { "match",            { { "app_id", app_id_regex(app_id) } } },
            { "default_floating", true                                   },
        };
        if (wnd.position_valid()) {
            rule["default_position"] = {
                { "x",      wnd.x      },
                { "y",      wnd.y      },
                { "anchor", "top_left" },
            };
        }
        if (wnd.size_valid()) {
            rule["default_floating_size_px"] = {
                { "width",  wnd.width  },
                { "height", wnd.height },
            };
        }
        rules.push_back(rule);

        std::ignore = request({
            { "cmd",  "config-set"                 },
            { "args", { rule_key, to_toml(rules) } },
        });
    }

private:
    /** Umbriel IPC env variable name. */
    static constexpr const char* ipc_env_path = "UMBRIEL_SOCKET";

    /** Config key of window rules. */
    static constexpr const char* rule_key = "window_rule";

    /**
     * Umbriel IPC message exchange: one JSON line per connection.
     * @param req request object
     * @return payload of the response ("ok" field), null on errors
     */
    static json request(const json& req)
    {
        UnixSocket ipc;
        if (!ipc.connect(getenv(ipc_env_path))) {
            return {};
        }

        const std::string msg = req.dump() + '\n';
        if (!ipc.write(msg.c_str(), msg.length())) {
            return {};
        }

        // compositor closes the connection after the response
        std::string response;
        while (true) {
            char buf[1024];
            const size_t sz = ipc.read(buf, sizeof(buf));
            if (sz == 0) {
                break;
            }
            response.append(buf, sz);
        }

        const json rsp = json::parse(response, nullptr, false);
        if (rsp.is_object() && rsp.contains("ok")) {
            return rsp["ok"];
        }
        if (rsp.is_object() && rsp.contains("err") && rsp["err"].is_string()) {
            Log::error("Umbriel IPC {}: {}", req.dump(),
                       rsp["err"].get<std::string>());
        } else {
            Log::error("Umbriel IPC {}: invalid response", req.dump());
        }
        return {};
    }

    /**
     * Make regular expression matching exactly the specified app id.
     * @param app_id application id
     * @return regular expression
     */
    static std::string app_id_regex(const std::string& app_id)
    {
        std::string re = "^";
        for (const char ch : app_id) {
            if (strchr(".^$|()[]{}*+?\\", ch)) {
                re += '\\';
            }
            re += ch;
        }
        re += '$';
        return re;
    }

    /**
     * Convert JSON value to TOML inline representation.
     * @param value JSON value
     * @return TOML string
     */
    static std::string to_toml(const json& value)
    {
        std::string toml;
        if (value.is_object()) {
            toml = "{ ";
            for (const auto& [key, val] : value.items()) {
                if (val.is_null()) {
                    continue;
                }
                if (toml.length() > 2) {
                    toml += ", ";
                }
                toml += json(key).dump(); // quoted key
                toml += " = ";
                toml += to_toml(val);
            }
            toml += " }";
        } else if (value.is_array()) {
            toml = "[";
            for (const auto& it : value) {
                if (it.is_null()) {
                    continue;
                }
                if (toml.length() > 1) {
                    toml += ", ";
                }
                toml += to_toml(it);
            }
            toml += ']';
        } else {
            // JSON strings, numbers and booleans are valid TOML values
            toml = value.dump();
        }
        return toml;
    }

    /**
     * Get origin of the output's usable area (global layout coordinates).
     * @param name output name
     * @return origin of the usable area
     */
    static Point get_output_origin(const std::string& name)
    {
        const json outputs = request({
            { "cmd", "outputs" },
        });
        if (!outputs.is_array()) {
            return {};
        }
        for (const auto& it : outputs) {
            if (!it.contains("name") || it["name"] != name) {
                continue;
            }
            for (const char* area : { "usable_area", "position" }) {
                if (!it.contains(area)) {
                    continue;
                }
                const json& pos = it[area];
                if (pos.contains("x") && pos.contains("y") &&
                    pos["x"].is_number() && pos["y"].is_number()) {
                    return {
                        .x = pos["x"].get<ssize_t>(),
                        .y = pos["y"].get<ssize_t>(),
                    };
                }
            }
        }
        return {};
    }

    /**
     * Get window geometry from json node.
     * @param node JSON node
     * @return rectangle geometry
     */
    [[nodiscard]] static Rectangle get_rect(const json& node)
    {
        Rectangle rect;

        if (node.is_object() && node.contains("x") && node.contains("y") &&
            node.contains("w") && node.contains("h")) {
            const json& x = node["x"];
            const json& y = node["y"];
            const json& width = node["w"];
            const json& height = node["h"];
            if (x.is_number() && y.is_number() && width.is_number() &&
                height.is_number()) {
                rect.x = x.get<ssize_t>();
                rect.y = y.get<ssize_t>();
                rect.width = width.get<size_t>();
                rect.height = height.get<size_t>();
            }
        }

        return rect;
    }
};
} // anonymous namespace

Compositor::Compositor()
{
    if (SwayIpc::available()) {
        type = Sway;
    } else if (HyprlandIpc::available()) {
        type = Hyprland;
    } else if (UmbrielIpc::available()) {
        type = Umbriel;
    }
}

Rectangle Compositor::get_focus() const
{
    switch (type) {
        case Sway:
            return SwayIpc::get_focus();
        case Hyprland:
            return HyprlandIpc::get_focus();
        case Umbriel:
            return UmbrielIpc::get_focus();
        default:
            break;
    }
    return {};
}

void Compositor::set_overlay(const Rectangle& wnd, std::string& app_id) const
{
    switch (type) {
        case Sway:
            SwayIpc::set_overlay(wnd);
            break;
        case Hyprland:
            HyprlandIpc::set_overlay(wnd, app_id);
            break;
        case Umbriel:
            UmbrielIpc::set_overlay(wnd, app_id);
            break;
        default:
            break;
    }
}
