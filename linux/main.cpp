#include "audio.h"

#include <gdk/gdkx.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <cstring>
#include <iterator>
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
    {Transparency::Automatic, "auto", "自动（无输入 3 秒后变淡）"},
    {Transparency::Opaque, "0", "0%（不透明）"},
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

unsigned accent(State state) {
    switch (state) {
        case State::Active: return 0x53ebc0;
        case State::Silent:
        case State::Weak: return 0xffc267;
        case State::Connecting:
        case State::Paused: return 0xb8c4d3;
        default: return 0xff747c;
    }
}

void color(cairo_t* cr, unsigned rgb) {
    cairo_set_source_rgb(cr, (rgb >> 16) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
}

void box(cairo_t* cr, double x, double y, double w, double h, double r, unsigned rgb) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -Pi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, Pi / 2);
    cairo_arc(cr, x + r, y + h - r, r, Pi / 2, Pi);
    cairo_arc(cr, x + r, y + r, r, Pi, 3 * Pi / 2);
    cairo_close_path(cr);
    color(cr, rgb);
    cairo_fill(cr);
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
    ~App() { g_clear_handle_id(&idleTimer, g_source_remove); }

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

        button = gtk_button_new();
        gtk_widget_set_name(button, "micbar-toggle");
        gtk_widget_set_size_request(button, 21, 21);
        gtk_widget_set_margin_end(button, 4);
        gtk_widget_set_halign(button, GTK_ALIGN_END);
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), button);
        auto* css = gtk_css_provider_new();
        gtk_css_provider_load_from_data(css,
            "#micbar-toggle { min-width: 21px; min-height: 21px; padding: 0; border: 0; border-radius: 11px;"
            " color: #b0baca; background: transparent; box-shadow: none; font: 14px Sans; }"
            "#micbar-toggle:hover, #micbar-toggle:focus { background: #3f4956; color: white; }", -1, nullptr);
        gtk_style_context_add_provider(gtk_widget_get_style_context(button), GTK_STYLE_PROVIDER(css),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
        g_signal_connect_swapped(button, "clicked", G_CALLBACK(toggle), this);
        g_signal_connect(window, "delete-event", G_CALLBACK(close), this);
        applyOpacity();
    }

    void setEnabled(bool on) {
        enabled = on;
        gtk_button_set_label(GTK_BUTTON(button), on ? "×" : "▶");
        gtk_widget_set_tooltip_text(button, on ? "暂停输入条" : "开启输入条");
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
        if (transparency != Transparency::Automatic || reading.state != State::Silent) {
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

    static void publish(void* data, Reading reading, const std::string& device) {
        auto& self = *static_cast<App*>(data);
        const bool stateChanged = self.reading.state != reading.state;
        const bool textChanged = stateChanged || self.device != device;
        if (textChanged) {
            self.device = device;
            const auto title = std::string("MicBar · ") + label(reading.state);
            gtk_window_set_title(GTK_WINDOW(self.window), title.c_str());
            const auto description = title + " · " + (device.empty() ? "系统默认输入" : device);
            gtk_widget_set_tooltip_text(self.drawing, description.c_str());
            atk_object_set_name(gtk_widget_get_accessible(self.drawing), description.c_str());
        }
        if (textChanged || self.reading.segments != reading.segments) {
            self.reading = reading;
            gtk_widget_queue_draw(self.drawing);
        }
        if (stateChanged) self.updateTransparency();
    }

    static gboolean draw(GtkWidget* widget, cairo_t* cr, gpointer data) {
        const auto value = static_cast<App*>(data)->reading;
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        box(cr, 0, 0, Width, Height, 16, 0x47515f);
        box(cr, 1, 1, Width - 2, Height - 2, 15, 0x171d26);

        const unsigned tint = accent(value.state);
        box(cr, 16, 8, 6, 13, 3, tint);
        color(cr, tint);
        cairo_set_line_width(cr, 1.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_arc(cr, 19, 17, 5.3, 0, Pi);
        cairo_stroke(cr);
        cairo_move_to(cr, 19, 22.3);
        cairo_line_to(cr, 19, 26);
        cairo_move_to(cr, 16, 26);
        cairo_line_to(cr, 22, 26);
        cairo_stroke(cr);

        auto* layout = gtk_widget_create_pango_layout(widget, label(value.state));
        auto* font = pango_font_description_from_string("Sans Medium 9");
        pango_layout_set_font_description(layout, font);
        pango_font_description_free(font);
        int textWidth, textHeight;
        pango_layout_get_pixel_size(layout, &textWidth, &textHeight);
        cairo_move_to(cr, 29 + (47 - textWidth) / 2.0, (Height - textHeight) / 2.0);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);

        for (int i = 0; i < Meter::Segments; ++i) {
            box(cr, 82 + i * 6, 11, 4, 12, 1.5, i < value.segments ? tint : 0x39434f);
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

    static gboolean press(GtkWidget*, GdkEventButton* event, gpointer data) {
        auto& self = *static_cast<App*>(data);
        if (event->button == GDK_BUTTON_SECONDARY) {
            gtk_menu_popup_at_pointer(GTK_MENU(self.menu()), reinterpret_cast<const GdkEvent*>(event));
        } else if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
            gtk_window_begin_move_drag(GTK_WINDOW(self.window), event->button,
                                       static_cast<int>(event->x_root), static_cast<int>(event->y_root), event->time);
        } else return FALSE;
        return TRUE;
    }

    GtkApplication* application;
    GtkWidget* window = nullptr;
    GtkWidget* drawing = nullptr;
    GtkWidget* button = nullptr;
    GtkStatusIcon* tray = nullptr;
    bool enabled = false;
    Transparency transparency = Transparency::Opaque;
    guint idleTimer = 0;
    bool idle = false;
    bool hovered = false;
    Reading reading{State::Paused};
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
    g_print("MicBar 1.1.0\n");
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
