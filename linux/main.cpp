#include "audio.h"

#include <gdk/gdkx.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace {
constexpr char AppId[] = "io.github.andyzyj.MicBar";
constexpr char Name[] = "麦克风输入条";
constexpr int Width = 248;
constexpr int Height = 34;
constexpr double Pi = 3.141592653589793;
constexpr guint IdleDelayMs = 3000;
constexpr double IdleOpacity = 0.35;

enum class Transparency { Automatic = -1, Opaque = 0, Quarter = 25, Half = 50, ThreeQuarters = 75 };

struct TransparencyChoice {
    Transparency mode;
    const char* token;
    const char* label;
};

constexpr TransparencyChoice TransparencyChoices[] = {
    {Transparency::Automatic, "auto", "自动（空闲 3 秒后变淡）"},
    {Transparency::Opaque, "0", "0%（原始玻璃效果）"},
    {Transparency::Quarter, "25", "25%"},
    {Transparency::Half, "50", "50%"},
    {Transparency::ThreeQuarters, "75", "75%"},
};

std::string transparencyPath() {
    return std::string(g_get_user_config_dir()) + "/" + AppId + "/transparency";
}

Transparency readTransparency() {
    char* contents = nullptr;
    gsize size = 0;
    if (!g_file_get_contents(transparencyPath().c_str(), &contents, &size, nullptr)) return Transparency::Opaque;
    std::string_view token(contents, size);
    if (!token.empty() && token.back() == '\n') token.remove_suffix(1);
    const auto choice = std::find_if(std::begin(TransparencyChoices), std::end(TransparencyChoices),
                                     [token](const auto& option) { return option.token == token; });
    g_free(contents);
    return choice == std::end(TransparencyChoices) ? Transparency::Opaque : choice->mode;
}

bool saveTransparency(const TransparencyChoice& choice) {
    const auto path = transparencyPath();
    const auto contents = std::string(choice.token) + '\n';
    char* directory = g_path_get_dirname(path.c_str());
    const bool saved = g_mkdir_with_parents(directory, 0700) == 0 &&
                       g_file_set_contents(path.c_str(), contents.c_str(), contents.size(), nullptr);
    g_free(directory);
    return saved;
}

const char* label(State state) {
    switch (state) {
        case State::Connecting: return "连接中";
        case State::Silent: return "无输入";
        case State::Weak: return "音量低";
        case State::Active: return "有输入";
        case State::Muted: return "已静音";
        case State::ZeroVolume: return "音量 0";
        case State::Missing: return "未连接";
        case State::Denied: return "无权限";
        case State::Unavailable: return "不可用";
        case State::Paused: return "已暂停";
    }
    return "";
}

unsigned labelColor(State state) {
    switch (state) {
        case State::Active:
        case State::Weak: return 0x19232f;
        case State::Silent:
        case State::Connecting:
        case State::Paused: return 0x435264;
        default: return 0xba3045;
    }
}

const char* muteLabel(MuteControl control) {
    switch (control) {
        case MuteControl::Mute: return "静音系统默认麦克风";
        case MuteControl::Unmute: return "取消系统默认麦克风静音";
        case MuteControl::Pending: return "正在切换系统麦克风静音";
        case MuteControl::Failed: return "系统麦克风静音切换未生效，单击重试";
        case MuteControl::Unavailable: return "当前无法切换系统麦克风静音";
    }
    return "";
}

unsigned segmentColor(Reading reading, int index) {
    if (reading.state == State::Weak) return 0x58958f;
    if (index == Meter::Segments - 1) return 0xd63842;
    if (index >= Meter::Segments - 3) return 0xbf8300;
    return 0x00897d;
}

void color(cairo_t* cr, unsigned rgb, double alpha = 1) {
    cairo_set_source_rgba(cr, (rgb >> 16) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

void pill(cairo_t* cr, double x, double y, double w, double h) {
    const double r = std::min(w, h) / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -Pi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, Pi / 2);
    cairo_arc(cr, x + r, y + h - r, r, Pi / 2, Pi);
    cairo_arc(cr, x + r, y + r, r, Pi, 3 * Pi / 2);
    cairo_close_path(cr);
    cairo_fill(cr);
}

struct GlassStop {
    double offset;
    unsigned rgb;
    double alpha;
};

cairo_surface_t* makeGlass(GtkWidget* widget) {
    const int scale = gtk_widget_get_scale_factor(widget);
    auto* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, Width * scale, Height * scale);
    cairo_surface_set_device_scale(surface, scale, scale);
    auto* cr = cairo_create(surface);
    const bool translucent = gtk_widget_is_composited(widget) &&
        gtk_widget_get_visual(widget) == gdk_screen_get_rgba_visual(gtk_widget_get_screen(widget));
    const auto layer = [&](double inset, std::initializer_list<GlassStop> stops) {
        auto* gradient = cairo_pattern_create_linear(0, 0, 0, Height);
        for (const auto& [offset, rgb, alpha] : stops) {
            cairo_pattern_add_color_stop_rgba(gradient, offset, (rgb >> 16) / 255.0,
                ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, translucent ? alpha : 1.0);
        }
        cairo_set_source(cr, gradient);
        cairo_pattern_destroy(gradient);
        pill(cr, inset, inset, Width - 2 * inset, Height - 2 * inset);
    };
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    layer(0, {{0, 0xffffff, 1}, {0.28, 0xf3f8ff, 0.86}, {0.62, 0x91a9be, 0.62},
              {0.94, 0xffffff, 0.94}, {1, 0xa3b6c9, 0.78}});
    layer(1, {{0, 0xffffff, 0.87}, {0.5, 0xe9f1fb, 0.73}, {1, 0xe5effb, 0.78}});
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    color(cr, 0x34475f, 0.22);
    for (int i = 0; i < Meter::Segments; ++i) pill(cr, 84 + i * 6, 11, 4, 12);
    cairo_destroy(cr);
    if (GDK_IS_X11_DISPLAY(gtk_widget_get_display(widget))) {
        auto* shape = translucent ? nullptr : gdk_cairo_region_create_from_surface(surface);
        gtk_widget_shape_combine_region(gtk_widget_get_toplevel(widget), shape);
        if (shape) cairo_region_destroy(shape);
    }
    return surface;
}

bool highlighted(GtkWidget* widget) {
    return gtk_widget_is_sensitive(widget) && ((gtk_widget_get_state_flags(widget) & GTK_STATE_FLAG_PRELIGHT) ||
                                               gtk_widget_has_visible_focus(widget));
}

void microphone(cairo_t* cr, AudioStatus status, bool highlight) {
    if (highlight) {
        color(cr, 0xffffff, 0.68);
        cairo_arc(cr, 19, 17, 12, 0, 2 * Pi);
        cairo_fill(cr);
    }
    const auto state = status.reading.state;
    const auto tint = status.muteControl == MuteControl::Unavailable ? 0x677589 : 0x19232f;
    color(cr, tint);
    pill(cr, 15.5, 8, 7, 12);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 1.5);
    cairo_move_to(cr, 25, 15.5);
    cairo_arc(cr, 19, 16.5, 6, 0, Pi);
    cairo_line_to(cr, 13, 15.5);
    cairo_move_to(cr, 19, 22.5);
    cairo_line_to(cr, 19, 26);
    cairo_move_to(cr, 16.5, 26);
    cairo_line_to(cr, 21.5, 26);
    cairo_stroke(cr);
    if (state == State::Muted) {
        cairo_move_to(cr, 12, 10);
        cairo_line_to(cr, 26, 24);
        cairo_set_line_width(cr, 4);
        color(cr, 0xf1f6fd);
        cairo_stroke_preserve(cr);
        cairo_set_line_width(cr, 1.5);
        color(cr, tint);
        cairo_stroke(cr);
    }
    if (status.otherAppActive) {
        color(cr, 0xffffff);
        cairo_arc(cr, 30, 10, 4.5, 0, 2 * Pi);
        cairo_fill(cr);
        color(cr, 0xff9500);
        cairo_arc(cr, 30, 10, 3.5, 0, 2 * Pi);
        cairo_fill(cr);
    }
}

std::string autostartPath() {
    return std::string(g_get_user_config_dir()) + "/autostart/" + AppId + ".desktop";
}

bool setAutostart(bool enable) {
    const auto path = autostartPath();
    if (!enable) return g_unlink(path.c_str()) == 0;
    char* executable = g_file_read_link("/proc/self/exe", nullptr);
    if (!executable) return false;
    std::string command = "\"";
    for (const char* at = executable; *at; ++at) {
        if (*at == '%') command += '%';
        if (std::strchr("\\\"`$", *at)) command += '\\';
        command += *at;
    }
    g_free(executable);
    command += "\" --startup";
    auto* file = g_key_file_new();
    g_key_file_set_string(file, "Desktop Entry", "Type", "Application");
    g_key_file_set_string(file, "Desktop Entry", "Name", "MicBar");
    g_key_file_set_string(file, "Desktop Entry", "Name[zh_CN]", Name);
    g_key_file_set_string(file, "Desktop Entry", "Exec", command.c_str());
    g_key_file_set_string(file, "Desktop Entry", "Icon", "audio-input-microphone");
    char* directory = g_path_get_dirname(path.c_str());
    const bool success = g_mkdir_with_parents(directory, 0700) == 0 &&
                         g_key_file_save_to_file(file, path.c_str(), nullptr);
    g_free(directory);
    g_key_file_unref(file);
    return success;
}

class App {
public:
    explicit App(GtkApplication* application) : application(application), audio(publish, this) {}
    ~App() {
        g_clear_handle_id(&idleTimer, g_source_remove);
        g_clear_pointer(&glass, cairo_surface_destroy);
        g_clear_object(&layout);
    }

    void show(bool startup) {
        if (window && startup) return;
        if (!window) createWindow();
        setEnabled(true);
    }

    void hide() {
        if (window) setEnabled(false);
    }

    void quit() {
        audio.enable(false);
        g_clear_handle_id(&idleTimer, g_source_remove);
        if (tray) g_clear_object(&tray);
        g_application_quit(G_APPLICATION(application));
    }

private:
    void createWindow() {
        transparency = readTransparency();
        window = gtk_application_window_new(application);
        gtk_widget_set_app_paintable(window, TRUE);
        gtk_widget_add_events(window, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
        g_signal_connect(window, "enter-notify-event", G_CALLBACK(pointerCrossed), this);
        g_signal_connect(window, "leave-notify-event", G_CALLBACK(pointerCrossed), this);
        g_signal_connect_swapped(window, "unmap", G_CALLBACK(clearHover), this);
        auto* screen = gtk_widget_get_screen(window);
        if (auto* visual = gdk_screen_get_rgba_visual(screen)) gtk_widget_set_visual(window, visual);
        auto* frame = GTK_WINDOW(window);
        gtk_window_set_default_size(frame, Width, Height);
        gtk_window_set_resizable(frame, FALSE);
        gtk_window_set_decorated(frame, FALSE);
        gtk_window_set_focus_on_map(frame, FALSE);
        gtk_window_set_skip_taskbar_hint(frame, TRUE);
        gtk_window_set_keep_above(frame, TRUE);
        gtk_window_set_icon_name(frame, "audio-input-microphone");
        auto* display = gtk_widget_get_display(window);
        if (GDK_IS_X11_DISPLAY(display)) {
            auto* monitor = gdk_display_get_primary_monitor(display);
            if (!monitor) monitor = gdk_display_get_monitor(display, 0);
            if (monitor) {
                GdkRectangle area;
                gdk_monitor_get_workarea(monitor, &area);
                gtk_window_move(frame, area.x + (area.width - Width) / 2, area.y + 8);
            }
            tray = gtk_status_icon_new_from_icon_name("audio-input-microphone");
            g_signal_connect_swapped(tray, "activate", G_CALLBACK(toggle), this);
            g_signal_connect_swapped(tray, "notify::embedded", G_CALLBACK(updateVisibility), this);
            g_signal_connect(tray, "popup-menu", G_CALLBACK(trayMenu), this);
        }

        auto* overlay = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(window), overlay);
        drawing = gtk_drawing_area_new();
        gtk_widget_set_size_request(drawing, Width, Height);
        gtk_widget_add_events(drawing, GDK_BUTTON_PRESS_MASK);
        gtk_container_add(GTK_CONTAINER(overlay), drawing);
        g_signal_connect(drawing, "draw", G_CALLBACK(draw), this);
        g_signal_connect(drawing, "button-press-event", G_CALLBACK(press), this);
        g_signal_connect_swapped(drawing, "composited-changed", G_CALLBACK(resetGlass), this);
        g_signal_connect_swapped(drawing, "notify::scale-factor", G_CALLBACK(resetGlass), this);
        layout = gtk_widget_create_pango_layout(drawing, nullptr);
        auto* font = pango_font_description_from_string("Sans Medium 12px");
        pango_layout_set_font_description(layout, font);
        pango_font_description_free(font);

        muteButton = gtk_button_new();
        gtk_widget_set_size_request(muteButton, 38, Height);
        gtk_widget_set_halign(muteButton, GTK_ALIGN_START);
        g_signal_connect(muteButton, "draw", G_CALLBACK(drawMicrophone), this);
        g_signal_connect(muteButton, "button-press-event", G_CALLBACK(press), this);
        g_signal_connect_swapped(muteButton, "activate", G_CALLBACK(prepareMute), this);
        g_signal_connect_swapped(muteButton, "clicked", G_CALLBACK(toggleMute), this);
        button = gtk_button_new();
        gtk_widget_set_size_request(button, 22, 22);
        gtk_widget_set_margin_end(button, 6);
        gtk_widget_set_halign(button, GTK_ALIGN_END);
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        auto* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css,
            "button { min-width: 0; min-height: 0; padding: 0; border: 0; box-shadow: none; }", -1, nullptr);
        for (auto* control : {muteButton, button}) {
            gtk_overlay_add_overlay(GTK_OVERLAY(overlay), control);
            gtk_style_context_add_provider(gtk_widget_get_style_context(control), GTK_STYLE_PROVIDER(css),
                                           GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        }
        g_object_unref(css);
        g_signal_connect(button, "draw", G_CALLBACK(drawButton), this);
        g_signal_connect_swapped(button, "clicked", G_CALLBACK(toggle), this);
        g_signal_connect(window, "delete-event", G_CALLBACK(close), this);
        applyOpacity();
    }

    void setEnabled(bool on) {
        enabled = on;
        const char* action = on ? "暂停输入条" : "开启输入条";
        gtk_widget_set_tooltip_text(button, action);
        atk_object_set_name(gtk_widget_get_accessible(button), action);
        gtk_widget_queue_draw(button);
        if (tray) {
            gtk_status_icon_set_from_icon_name(tray, on ? "audio-input-microphone" : "microphone-sensitivity-muted");
            gtk_status_icon_set_tooltip_text(tray, on ? "MicBar · 单击暂停" : "MicBar · 单击开启");
        }
        audio.enable(on);
        updateVisibility(this);
    }

    static void updateVisibility(App* self) {
        if (!self->button) return;
        if (self->enabled || !self->tray || !gtk_status_icon_is_embedded(self->tray)) gtk_widget_show_all(self->window);
        else gtk_widget_hide(self->window);
    }

    static void toggle(App* self) { self->setEnabled(!self->enabled); }

    static void prepareMute(App* self) { self->pressedMuteTarget = self->audio.muteTarget(); }

    static void toggleMute(App* self) {
        const auto target = self->pressedMuteTarget.value_or(self->audio.muteTarget());
        self->pressedMuteTarget.reset();
        self->audio.setMute(target);
    }

    static gboolean close(GtkWidget*, GdkEvent*, gpointer data) {
        static_cast<App*>(data)->quit();
        return TRUE;
    }

    void applyOpacity() {
        const double opacity = transparency == Transparency::Automatic
            ? (idle && !hovered ? IdleOpacity : 1.0)
            : 1.0 - static_cast<int>(transparency) / 100.0;
        gtk_widget_set_opacity(window, opacity);
    }

    void updateTransparency() {
        if (transparency != Transparency::Automatic || status.reading.state != State::Silent ||
            status.otherAppActive || status.muteControl == MuteControl::Pending || status.muteControl == MuteControl::Failed) {
            g_clear_handle_id(&idleTimer, g_source_remove);
            idle = false;
        } else if (!idleTimer && !idle) {
            idleTimer = g_timeout_add(IdleDelayMs, idleElapsed, this);
        }
        applyOpacity();
    }

    static gboolean idleElapsed(gpointer data) {
        auto& self = *static_cast<App*>(data);
        self.idleTimer = 0;
        self.idle = true;
        self.applyOpacity();
        return G_SOURCE_REMOVE;
    }

    static gboolean pointerCrossed(GtkWidget*, GdkEventCrossing* event, gpointer data) {
        auto& self = *static_cast<App*>(data);
        if (event->detail != GDK_NOTIFY_INFERIOR) self.setHovered(event->type == GDK_ENTER_NOTIFY);
        return FALSE;
    }

    void setHovered(bool overBar) {
        if (overBar == hovered) return;
        hovered = overBar;
        if (transparency == Transparency::Automatic && idle) applyOpacity();
    }

    static void clearHover(App* self) { self->setHovered(false); }

    static void publish(void* data, AudioStatus status, const std::string& device) {
        auto& self = *static_cast<App*>(data);
        const bool stateChanged = self.status.reading.state != status.reading.state ||
                                  self.status.otherAppActive != status.otherAppActive ||
                                  self.status.muteControl != status.muteControl;
        const bool textChanged = stateChanged || self.device != device;
        const bool levelsChanged = self.status.reading.segments != status.reading.segments;
        self.status = status;
        if (textChanged) {
            self.device = device;
            const auto* text = label(status.reading.state);
            const auto title = std::string("MicBar · ") + text;
            gtk_window_set_title(GTK_WINDOW(self.window), title.c_str());
            auto description = title + " · " + (device.empty() ? "系统默认输入" : device);
            const bool failed = status.muteControl == MuteControl::Failed;
            if (status.otherAppActive) description += " · 其他应用正在使用麦克风";
            if (failed) description += " · 静音切换未生效";
            gtk_widget_set_tooltip_text(self.drawing, description.c_str());
            atk_object_set_name(gtk_widget_get_accessible(self.drawing), description.c_str());
            pango_layout_set_text(self.layout, failed ? "未生效" : text, -1);
            const bool available = status.muteControl != MuteControl::Unavailable && status.muteControl != MuteControl::Pending;
            gtk_widget_set_sensitive(self.muteButton, available);
            gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(gtk_widget_get_parent(self.muteButton)), self.muteButton, !available);
            const auto action = std::string(muteLabel(status.muteControl)) +
                                (status.otherAppActive ? " · 其他应用正在使用麦克风" : "");
            gtk_widget_set_tooltip_text(self.muteButton, action.c_str());
            atk_object_set_name(gtk_widget_get_accessible(self.muteButton), action.c_str());
            gtk_widget_queue_draw(self.muteButton);
            gtk_widget_queue_draw(self.drawing);
        } else if (levelsChanged) {
            gtk_widget_queue_draw_area(self.drawing, 84, 11, Meter::Segments * 6 - 2, 12);
        }
        if (stateChanged) self.updateTransparency();
    }

    static gboolean drawMicrophone(GtkWidget* widget, cairo_t* cr, gpointer data) {
        microphone(cr, static_cast<App*>(data)->status, highlighted(widget));
        return TRUE;
    }

    static gboolean drawButton(GtkWidget* widget, cairo_t* cr, gpointer data) {
        const bool over = highlighted(widget);
        color(cr, 0xffffff, over ? 0.96 : 0.57);
        cairo_arc(cr, 11, 11, 11, 0, 2 * Pi);
        cairo_fill(cr);
        color(cr, over ? 0x19232f : 0x435264);
        if (static_cast<App*>(data)->enabled) {
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_width(cr, 1.5);
            cairo_move_to(cr, 7.5, 7.5);
            cairo_line_to(cr, 14.5, 14.5);
            cairo_move_to(cr, 14.5, 7.5);
            cairo_line_to(cr, 7.5, 14.5);
            cairo_stroke(cr);
        } else {
            cairo_move_to(cr, 8, 6);
            cairo_line_to(cr, 16, 11);
            cairo_line_to(cr, 8, 16);
            cairo_fill(cr);
        }
        return TRUE;
    }

    static void resetGlass(App* self) {
        g_clear_pointer(&self->glass, cairo_surface_destroy);
        gtk_widget_queue_draw(self->drawing);
    }

    static gboolean draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
        auto& self = *static_cast<App*>(data);
        const auto value = self.status.reading;
        if (!self.glass) self.glass = makeGlass(widget);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr, self.glass, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

        double left, top, right, bottom;
        cairo_clip_extents(cr, &left, &top, &right, &bottom);
        if (left < 84) {
            color(cr, self.status.muteControl == MuteControl::Failed ? 0xba3045 : labelColor(value.state));
            int textWidth, textHeight;
            pango_layout_get_pixel_size(self.layout, &textWidth, &textHeight);
            cairo_move_to(cr, 58 - textWidth / 2.0, (Height - textHeight) / 2.0);
            pango_cairo_show_layout(cr, self.layout);
        }
        for (int i = 0; i < value.segments; ++i) {
            color(cr, segmentColor(value, i));
            pill(cr, 84 + i * 6, 11, 4, 12);
        }
        return TRUE;
    }

    GtkWidget* menu() {
        auto* popup = gtk_menu_new();
        gtk_menu_attach_to_widget(GTK_MENU(popup), window, nullptr);
        auto* toggleItem = gtk_menu_item_new_with_label(enabled ? "暂停输入条" : "开启输入条");
        auto* startup = gtk_check_menu_item_new_with_label("登录时启动");
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(startup), g_file_test(autostartPath().c_str(), G_FILE_TEST_EXISTS));
        auto* quitItem = gtk_menu_item_new_with_label("退出 MicBar");
        gtk_menu_shell_append(GTK_MENU_SHELL(popup), toggleItem);
        gtk_menu_shell_append(GTK_MENU_SHELL(popup), startup);
        gtk_menu_shell_append(GTK_MENU_SHELL(popup), transparencyMenu());
        gtk_menu_shell_append(GTK_MENU_SHELL(popup), quitItem);
        g_signal_connect_swapped(toggleItem, "activate", G_CALLBACK(toggle), this);
        g_signal_connect(startup, "toggled", G_CALLBACK(startupToggled), this);
        g_signal_connect_swapped(quitItem, "activate", G_CALLBACK(quitFromMenu), this);
        g_signal_connect(popup, "selection-done", G_CALLBACK(gtk_widget_destroy), nullptr);
        gtk_widget_show_all(popup);
        return popup;
    }

    GtkWidget* transparencyMenu() {
        auto* item = gtk_menu_item_new_with_label("透明度");
        auto* submenu = gtk_menu_new();
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), submenu);
        GtkRadioMenuItem* group = nullptr;
        for (gsize i = 0; i < std::size(TransparencyChoices); ++i) {
            const auto& choice = TransparencyChoices[i];
            if (choice.mode == Transparency::Opaque) {
                gtk_menu_shell_append(GTK_MENU_SHELL(submenu), gtk_separator_menu_item_new());
            }
            auto* option = gtk_radio_menu_item_new_with_label_from_widget(group, choice.label);
            group = GTK_RADIO_MENU_ITEM(option);
            if (choice.mode == transparency) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(option), TRUE);
            g_object_set_data(G_OBJECT(option), "transparency-id", GSIZE_TO_POINTER(i + 1));
            g_signal_connect(option, "toggled", G_CALLBACK(transparencyToggled), this);
            gtk_menu_shell_append(GTK_MENU_SHELL(submenu), option);
        }
        return item;
    }

    static void transparencyToggled(GtkCheckMenuItem* item, gpointer data) {
        if (!gtk_check_menu_item_get_active(item)) return;
        auto& self = *static_cast<App*>(data);
        const gsize id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(item), "transparency-id"));
        if (!id || id > std::size(TransparencyChoices)) return;
        const auto& choice = TransparencyChoices[id - 1];
        if (choice.mode == self.transparency) return;
        self.transparency = choice.mode;
        self.updateTransparency();
        if (!saveTransparency(choice)) self.warn("无法保存透明度设置。");
    }

    static void startupToggled(GtkCheckMenuItem* item, gpointer data) {
        auto& self = *static_cast<App*>(data);
        if (setAutostart(gtk_check_menu_item_get_active(item))) return;
        self.warn("无法保存登录启动设置。");
    }

    void warn(const char* message) {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_DESTROY_WITH_PARENT,
                                             GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", message);
        g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_widget_destroy), dialog);
        gtk_widget_show(dialog);
    }

    static void quitFromMenu(App* self) { self->quit(); }

    static void trayMenu(GtkStatusIcon* icon, guint button, guint time, gpointer data) {
        auto& self = *static_cast<App*>(data);
        gtk_menu_popup(GTK_MENU(self.menu()), nullptr, nullptr, gtk_status_icon_position_menu, icon, button, time);
    }

    static gboolean press(GtkWidget* widget, GdkEventButton* event, gpointer data) {
        auto& self = *static_cast<App*>(data);
        if (event->button == GDK_BUTTON_SECONDARY) {
            gtk_menu_popup_at_pointer(GTK_MENU(self.menu()), reinterpret_cast<const GdkEvent*>(event));
        } else if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
            if (widget == self.muteButton) {
                prepareMute(&self);
                return FALSE;
            }
            gtk_window_begin_move_drag(GTK_WINDOW(self.window), event->button,
                                       static_cast<int>(event->x_root), static_cast<int>(event->y_root), event->time);
        } else return FALSE;
        return TRUE;
    }

    GtkApplication* application;
    GtkWidget* window = nullptr;
    GtkWidget* drawing = nullptr;
    GtkWidget* muteButton = nullptr;
    GtkWidget* button = nullptr;
    cairo_surface_t* glass = nullptr;
    PangoLayout* layout = nullptr;
    GtkStatusIcon* tray = nullptr;
    bool enabled = false;
    Transparency transparency = Transparency::Opaque;
    guint idleTimer = 0;
    bool idle = false;
    bool hovered = false;
    std::optional<MuteTarget> pressedMuteTarget;
    AudioStatus status;
    std::string device;
    Audio audio;
};

gint command(GApplication*, GApplicationCommandLine* commandLine, gpointer data) {
    auto& app = *static_cast<App*>(data);
    auto* options = g_application_command_line_get_options_dict(commandLine);
    if (g_variant_dict_contains(options, "quit")) app.quit();
    else if (g_variant_dict_contains(options, "hide")) app.hide();
    else app.show(g_variant_dict_contains(options, "startup"));
    return 0;
}

gint localOptions(GApplication*, GVariantDict* options, gpointer) {
    if (!g_variant_dict_contains(options, "version")) return -1;
    g_print("MicBar 1.2.0\n");
    return 0;
}
}

int main(int argc, char** argv) {
    auto* application = gtk_application_new(AppId, G_APPLICATION_HANDLES_COMMAND_LINE);
    App app(application);
    auto* api = G_APPLICATION(application);
    g_application_add_main_option(api, "show", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, "开启输入条", nullptr);
    g_application_add_main_option(api, "hide", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, "暂停输入条", nullptr);
    g_application_add_main_option(api, "quit", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, "退出 MicBar", nullptr);
    g_application_add_main_option(api, "startup", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_NONE, "登录时启动", nullptr);
    g_application_add_main_option(api, "version", 0, G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, "打印版本号", nullptr);
    g_signal_connect(api, "command-line", G_CALLBACK(command), &app);
    g_signal_connect(api, "handle-local-options", G_CALLBACK(localOptions), nullptr);
    const int result = g_application_run(api, argc, argv);
    g_object_unref(application);
    return result;
}
