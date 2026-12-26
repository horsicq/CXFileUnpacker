/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * --smoke-gui=<check>: drives the real macOS window through its controls,
 * menu bar and keyboard. Part of ui.c, which includes it once; run by
 * tests/test_gui_smoke_macos.py, which makes the archives.
 *
 * Not covered: the system's file and folder panels (replaced by
 * ui->smoke_choice) and the pop-up tracking loop of the context menu. */

#include <sys/stat.h>

#define GUI_CHECK(condition)                                                                 \
    do {                                                                                     \
        if (!(condition)) {                                                                  \
            char *shown_status = widget_text(ui->status);                                    \
            fprintf(stderr, "GUI smoke %s, line %d: %s (status: %s)\n", ui->gui_smoke, __LINE__, #condition, shown_status ? shown_status : ""); \
            free(shown_status);                                                              \
            return 0;                                                                        \
        }                                                                                    \
    } while (0)

/* One turn of the main loop in xfu_ui_run. */
static int gui_pump(ui_state *ui)
{
    if (xxwidgets_app_poll(ui->app, 5) != XXWIDGETS_OK) return 0;
    sync_shell(ui);
    if (ui->pending_action) run_native_action(ui);
    if (ui->pending_command != XFU_COMMAND_NONE && !ui->job) {
        xfu_command command = ui->pending_command;
        ui->pending_command = XFU_COMMAND_NONE;
        ui->exit_code = -1;
        if (!start_job(ui, command)) return 0;
    }
    drain_job(ui);
    resize_native(ui);
    return 1;
}

/* Until nothing is queued or running. The last operation's result is in
 * ui->exit_code, -1 when there was none. */
static int gui_settle(ui_state *ui)
{
    uint64_t start = progress_clock();
    int turns = 0;
    do {
        if (!gui_pump(ui) || progress_clock() - start > 20000) return 0;
    } while (++turns < 4 || ui->job || ui->pending_action || ui->pending_command != XFU_COMMAND_NONE);
    return 1;
}

static int gui_text_is(xxwidgets_widget *widget, const char *expected)
{
    char *text = widget_text(widget);
    int same = text && !strcmp(text, expected);
    free(text);
    return same;
}

static int gui_text_has(xxwidgets_widget *widget, const char *expected)
{
    char *text = widget_text(widget);
    int found = text && strstr(text, expected) != NULL;
    free(text);
    return found;
}

static int gui_click(ui_state *ui, xxwidgets_widget *widget)
{
    ui->exit_code = -1;
    return xxwidgets_widget_click(widget) == XXWIDGETS_OK && gui_settle(ui);
}

static int gui_menu(ui_state *ui, int action)
{
    ui->exit_code = -1;
    return xfu_native_shell_smoke_menu(ui->shell, action, 1) == 1 && gui_settle(ui);
}

static int gui_key(ui_state *ui, const char *key, int command, int shift)
{
    ui->exit_code = -1;
    xfu_native_shell_smoke_key(ui->shell, key, command, shift);
    return gui_settle(ui);
}

static int gui_open(ui_state *ui, const char *path)
{
    ui->smoke_choice = path;
    return gui_click(ui, ui->open) && ui->exit_code == 0;
}

/* Row of a member of the shown folder, selected; 0 when it is not there. */
static int gui_select(ui_state *ui, const char *name)
{
    size_t row, count = xxwidgets_archivebrowser_visible_count(ui->members);
    for (row = 0; row < count; ++row) {
        xxwidgets_archive_browser_entry entry;
        size_t source;
        xxwidgets_event event = {.type = XXWIDGETS_EVENT_SELECT, .widget = ui->members, .value = (int)row};
        if (xxwidgets_archivebrowser_get_entry(ui->members, row, &source, &entry) != XXWIDGETS_OK || !entry.path || strcmp(entry.path, name)) continue;
        if (xxwidgets_archivebrowser_set_selection(ui->members, &row, 1) != XXWIDGETS_OK) return 0;
        on_event(ui->app, &event, ui);
        return 1;
    }
    return 0;
}

static int gui_file_exists(const char *folder, const char *name)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    return access(path, F_OK) == 0;
}

/* Every visible control lies inside the window, none covers another, and
 * captions fit. */
static int gui_check_layout(ui_state *ui, const char *when)
{
    xxwidgets_rect frames[64];
    xxwidgets_widget *widgets[64], *child;
    size_t count = 0, index, i, j;
    int width, height;
    if (xxwidgets_window_get_client_size(ui->window, &width, &height) != XXWIDGETS_OK) return 0;
    for (index = 0; (child = xxwidgets_widget_child(ui->window, index)) != NULL; ++index) {
        if (!xxwidgets_widget_is_visible(child)) continue;
        if (count == 64 || xxwidgets_widget_get_native_frame(child, &frames[count]) != XXWIDGETS_OK) return 0;
        widgets[count++] = child;
    }
    for (i = 0; i < count; ++i) {
        xxwidgets_rect a = frames[i];
        xxwidgets_kind kind = xxwidgets_widget_kind(widgets[i]);
        char *text = widget_text(widgets[i]);
        int wanted_width, wanted_height, okay = 1;
        if (a.x < -1 || a.y < -1 || a.x + a.width > width + 1 || a.y + a.height > height + 1) {
            fprintf(stderr, "%s: \"%s\" (%d,%d %dx%d) leaves the %dx%d window\n", when, text ? text : "", a.x, a.y, a.width, a.height, width, height);
            okay = 0;
        }
        if ((kind == XXWIDGETS_BUTTON || kind == XXWIDGETS_CHECKBOX) && xxwidgets_widget_get_preferred_size(widgets[i], &wanted_width, &wanted_height) == XXWIDGETS_OK &&
            wanted_width > a.width + 1) {
            fprintf(stderr, "%s: \"%s\" needs %d units, has %d\n", when, text ? text : "", wanted_width, a.width);
            okay = 0;
        }
        for (j = 0; j < i; ++j) {
            xxwidgets_rect b = frames[j];
            int across = (a.x + a.width < b.x + b.width ? a.x + a.width : b.x + b.width) - (a.x > b.x ? a.x : b.x);
            int down = (a.y + a.height < b.y + b.height ? a.y + a.height : b.y + b.height) - (a.y > b.y ? a.y : b.y);
            if (across > 1 && down > 1) {
                char *other = widget_text(widgets[j]);
                fprintf(stderr, "%s: \"%s\" and \"%s\" overlap by %dx%d\n", when, text ? text : "", other ? other : "", across, down);
                free(other);
                okay = 0;
            }
        }
        free(text);
        if (!okay) return 0;
    }
    return count > 0;
}

static int gui_layout(ui_state *ui, const char *archive)
{
    static const int sizes[][2] = {{74, 20}, {82, 26}, {110, 36}, {96, 30}};
    xxwidgets_widget *shown[] = {ui->open, ui->extract, ui->test, ui->copy_path, ui->info, ui->type_label, ui->file_type, ui->force, ui->advanced,
                                 ui->password_label, ui->password, ui->get_password, ui->members, ui->metadata, ui->status};
    xxwidgets_widget *replaced[] = {ui->archive_label, ui->archive_path, ui->archive_browse, ui->output_label, ui->output_dir, ui->quit,
                                    ui->options, ui->about_button, ui->formats_button, ui->help};
    size_t i;
    int options;
    GUI_CHECK(gui_open(ui, archive));
    for (i = 0; i < sizeof(shown) / sizeof(shown[0]); ++i) GUI_CHECK(xxwidgets_widget_is_visible(shown[i]));
    for (i = 0; i < sizeof(replaced) / sizeof(replaced[0]); ++i) GUI_CHECK(!xxwidgets_widget_is_visible(replaced[i]));
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        for (options = 0; options < 4; ++options) {
            char when[80];
            xxwidgets_rect bounds = {3, 3, sizes[i][0], sizes[i][1]}, members;
            snprintf(when, sizeof(when), "%dx%d advanced=%d log=%d", sizes[i][0], sizes[i][1], options & 1, options >> 1);
            GUI_CHECK(xxwidgets_widget_set_rect(ui->window, bounds) == XXWIDGETS_OK);
            change_advanced(ui, options & 1);
            ui->log_visible = options >> 1;
            layout(ui, ui->columns, ui->rows);
            GUI_CHECK(gui_settle(ui));
            GUI_CHECK(ui->columns == sizes[i][0] && ui->rows == sizes[i][1]);
            GUI_CHECK(xxwidgets_widget_get_rect(ui->members, &members) == XXWIDGETS_OK && members.width == sizes[i][0]);
            GUI_CHECK(gui_check_layout(ui, when));
        }
    }
    return 1;
}

static int gui_information_seen;
static int gui_close_dialog(xxwidgets_widget *window, void *user)
{
    (void)window;
    (void)user;
    ++gui_information_seen;
    return 1;
}

static int gui_toolbar(ui_state *ui, const char *archive)
{
    char unpacked[PATH_MAX];
    snprintf(unpacked, sizeof(unpacked), "%.*s.unp", (int)strlen(archive) - 4, archive); /* sample.zip: sample.unp */
    GUI_CHECK(gui_open(ui, archive));
    GUI_CHECK(xxwidgets_archivebrowser_count(ui->members) == 3 && gui_text_is(ui->status, "Archive opened."));
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code == 0);
    GUI_CHECK(gui_select(ui, "readme.txt") && gui_click(ui, ui->copy_path));
    GUI_CHECK(ui->smoke_copied && !strcmp(ui->smoke_copied, "readme.txt") && gui_text_is(ui->status, "Path copied."));
    gui_information_seen = 0;
    GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, gui_close_dialog, ui) == XXWIDGETS_OK);
    GUI_CHECK(gui_click(ui, ui->info) && gui_information_seen == 1);
    GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, NULL, NULL) == XXWIDGETS_OK);
    GUI_CHECK(!gui_file_exists(unpacked, "readme.txt"));
    GUI_CHECK(gui_click(ui, ui->extract) && ui->exit_code == 0 && gui_text_has(ui->status, "Extract"));
    GUI_CHECK(gui_file_exists(unpacked, "readme.txt") && gui_file_exists(unpacked, "folder/hello.txt"));
    /* Nothing chosen in the file panel: the listing stays. */
    ui->smoke_choice = NULL;
    GUI_CHECK(gui_click(ui, ui->open) && ui->exit_code == -1 && xxwidgets_archivebrowser_count(ui->members) == 3);
    return 1;
}

static int gui_fields(ui_state *ui, const char *archive)
{
    char *password = NULL;
    int value = -1, before;
    GUI_CHECK(gui_open(ui, archive));
    /* Unpack type. */
    GUI_CHECK(xxwidgets_combobox_count(ui->file_type) >= 1 && xxwidgets_widget_is_enabled(ui->file_type));
    GUI_CHECK(xxwidgets_widget_select(ui->file_type, 0) == XXWIDGETS_OK && gui_settle(ui) && ui->exit_code == 0);
    GUI_CHECK(xxwidgets_archivebrowser_count(ui->members) == 3);
    /* Checkboxes, each both ways, with their settings. */
    GUI_CHECK(xxwidgets_widget_get_value(ui->force, &before) == XXWIDGETS_OK);
    GUI_CHECK(gui_click(ui, ui->force) && ui->force_enabled == !before && xxwidgets_settings_get_bool(ui->settings, UI_SETTING_FORCE, before) == !before);
    GUI_CHECK(gui_click(ui, ui->force) && ui->force_enabled == before);
    GUI_CHECK(!ui->advanced_visible && !xxwidgets_widget_is_visible(ui->details));
    GUI_CHECK(gui_select(ui, "readme.txt"));
    GUI_CHECK(gui_click(ui, ui->advanced) && ui->advanced_visible && xxwidgets_widget_is_visible(ui->details));
    GUI_CHECK(xxwidgets_listbox_count(ui->details) > 0 && xxwidgets_archivebrowser_column_count(ui->members) > 5);
    GUI_CHECK(gui_click(ui, ui->advanced) && !ui->advanced_visible && !xxwidgets_widget_is_visible(ui->details));
    /* Password field and its button; a plain archive has none to find. */
    GUI_CHECK(xxwidgets_widget_focus(ui->password) == XXWIDGETS_OK && xxwidgets_widget_has_focus(ui->password) == 1);
    GUI_CHECK(xxwidgets_widget_set_text(ui->password, "typed") == XXWIDGETS_OK);
    password_edited(ui);
    GUI_CHECK(password_snapshot(ui, &password) && password && !strcmp(password, "typed"));
    free_password(password);
    GUI_CHECK(gui_click(ui, ui->get_password) && gui_text_is(ui->password, "typed"));
    /* Progress, status, log. */
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code == 0);
    GUI_CHECK(xxwidgets_widget_get_value(ui->progress, &value) == XXWIDGETS_OK && value == 100 && gui_text_is(ui->status, "Test passed. No errors found."));
    GUI_CHECK(xxwidgets_listbox_count(ui->log) > 0 && !xxwidgets_widget_is_visible(ui->log));
    return 1;
}

static int gui_members(ui_state *ui, const char *archive)
{
    xxwidgets_event event = {.type = XXWIDGETS_EVENT_ACTIVATE, .widget = ui->members};
    size_t rows[] = {0, 1};
    GUI_CHECK(gui_open(ui, archive));
    GUI_CHECK(xxwidgets_archivebrowser_visible_count(ui->members) == 3 || xxwidgets_archivebrowser_visible_count(ui->members) == 2);
    GUI_CHECK(gui_select(ui, "readme.txt") && gui_text_has(ui->metadata, "readme.txt") && !gui_text_has(ui->metadata, "unknown"));
    {
        static const struct {
            uint64_t size;
            const char *text;
        } sizes[] = {{0, "0 bytes"}, {1, "1 byte"}, {999, "999 bytes"}, {1000, "1.0 KB"}, {999900, "999.9 KB"}, {999960, "1.0 MB"}, {UINT64_MAX, "18.4 EB"}};
        char text[40];
        size_t i;
        for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
            readable_size(ui, sizes[i].size, text, sizeof(text));
            GUI_CHECK(!strcmp(text, sizes[i].text));
        }
    }
    /* Double-clicking a file shows its information. */
    gui_information_seen = 0;
    GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, gui_close_dialog, ui) == XXWIDGETS_OK);
    on_event(ui->app, &event, ui);
    GUI_CHECK(gui_settle(ui) && gui_information_seen == 1);
    GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, NULL, NULL) == XXWIDGETS_OK);
    /* Folders: in, up, in, root. */
    GUI_CHECK(gui_select(ui, "folder/"));
    ui->pending_action = XFU_SHELL_ENTER_FOLDER;
    GUI_CHECK(gui_settle(ui) && !strcmp(xxwidgets_archivebrowser_directory(ui->members), "folder/") && gui_select(ui, "folder/hello.txt"));
    ui->pending_action = XFU_SHELL_UP;
    GUI_CHECK(gui_settle(ui) && !xxwidgets_archivebrowser_directory(ui->members)[0]);
    GUI_CHECK(xxwidgets_archivebrowser_set_directory(ui->members, "folder") == XXWIDGETS_OK && gui_menu(ui, XFU_SHELL_ROOT));
    GUI_CHECK(!xxwidgets_archivebrowser_directory(ui->members)[0]);
    /* Several rows, sorting, columns. */
    GUI_CHECK(xxwidgets_archivebrowser_set_selection(ui->members, rows, 2) == XXWIDGETS_OK && xxwidgets_archivebrowser_selection_count(ui->members) == 2);
    GUI_CHECK(xxwidgets_archivebrowser_column_count(ui->members) == 5);
    GUI_CHECK(xxwidgets_archivebrowser_sort(ui->members, (xxwidgets_archive_column)1, 1) == XXWIDGETS_OK && gui_settle(ui));
    return 1;
}

static int gui_menu_bar(ui_state *ui, const char *archive)
{
    static const int commands[] = {XFU_SHELL_OPEN, XFU_SHELL_EXTRACT, XFU_SHELL_EXTRACT_SELECTED, XFU_SHELL_TEST, XFU_SHELL_QUIT, XFU_SHELL_ROOT, XFU_SHELL_REFRESH,
                                   XFU_SHELL_LOG, XFU_SHELL_COPY, XFU_SHELL_INFO, XFU_SHELL_CANCEL, XFU_SHELL_OPTIONS, XFU_SHELL_FORMATS, XFU_SHELL_ABOUT,
                                   XFU_SHELL_UP, XFU_SHELL_REVEAL_ARCHIVE, XFU_SHELL_REVEAL_OUTPUT, XFU_SHELL_SELECT_ALL, XFU_SHELL_SELECT_NONE,
                                   XFU_SHELL_ADVANCED, XFU_SHELL_FORCE, XFU_SHELL_GET_PASSWORD, XFU_SHELL_CLEAR_LOG, XFU_SHELL_SHORTCUTS};
    char unpacked[PATH_MAX];
    size_t i;
    snprintf(unpacked, sizeof(unpacked), "%.*s.unp", (int)strlen(archive) - 4, archive); /* sample.zip: sample.unp */
    for (i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, commands[i], 0) >= 0);
    /* No archive yet. */
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_EXTRACT, 0) == 0 && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_TEST, 0) == 0);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_CANCEL, 0) == 0);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_SELECT_ALL, 0) == 0 && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_GET_PASSWORD, 0) == 0);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_REVEAL_ARCHIVE) && gui_text_is(ui->status, "Open an archive first.") && !ui->smoke_revealed);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_REVEAL_OUTPUT) && gui_text_is(ui->status, "Nothing has been extracted yet."));
    /* The empty window says what to do, until an archive is open. */
    GUI_CHECK(xfu_native_shell_smoke_hint(ui->shell));
    ui->smoke_choice = archive;
    GUI_CHECK(gui_menu(ui, XFU_SHELL_OPEN) && ui->exit_code == 0 && xxwidgets_archivebrowser_count(ui->members) == 3);
    GUI_CHECK(!xfu_native_shell_smoke_hint(ui->shell));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_TEST) && ui->exit_code == 0);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_REVEAL_ARCHIVE) && ui->smoke_revealed && !strcmp(ui->smoke_revealed, archive));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_SELECT_ALL) &&
              xxwidgets_archivebrowser_selection_count(ui->members) == xxwidgets_archivebrowser_visible_count(ui->members) && gui_text_has(ui->metadata, "items selected"));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_SELECT_NONE) && !xxwidgets_archivebrowser_selection_count(ui->members));
    GUI_CHECK(xxwidgets_archivebrowser_set_directory(ui->members, "folder") == XXWIDGETS_OK && gui_menu(ui, XFU_SHELL_UP));
    GUI_CHECK(!xxwidgets_archivebrowser_directory(ui->members)[0]);
    /* The toggles change with their checkboxes and show a check mark. */
    GUI_CHECK(xfu_native_shell_smoke_checked(ui->shell, XFU_SHELL_ADVANCED) == 0 && gui_menu(ui, XFU_SHELL_ADVANCED) && ui->advanced_visible);
    GUI_CHECK(xfu_native_shell_smoke_checked(ui->shell, XFU_SHELL_ADVANCED) == 1 && gui_menu(ui, XFU_SHELL_ADVANCED) && !ui->advanced_visible);
    GUI_CHECK(xfu_native_shell_smoke_checked(ui->shell, XFU_SHELL_FORCE) == 1 && gui_menu(ui, XFU_SHELL_FORCE) && !ui->force_enabled);
    GUI_CHECK(xfu_native_shell_smoke_checked(ui->shell, XFU_SHELL_FORCE) == 0 && gui_menu(ui, XFU_SHELL_FORCE) && ui->force_enabled);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_GET_PASSWORD) && xfu_native_shell_smoke_checked(ui->shell, XFU_SHELL_ADVANCED) == 0);
    GUI_CHECK(xxwidgets_listbox_count(ui->log) > 0 && gui_menu(ui, XFU_SHELL_CLEAR_LOG) && !xxwidgets_listbox_count(ui->log));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_REFRESH) && ui->exit_code == 0);
    GUI_CHECK(!ui->log_visible && gui_menu(ui, XFU_SHELL_LOG) && ui->log_visible && xxwidgets_widget_is_visible(ui->log));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_LOG) && !ui->log_visible && !xxwidgets_widget_is_visible(ui->log));
    GUI_CHECK(gui_select(ui, "readme.txt") && gui_menu(ui, XFU_SHELL_COPY) && ui->smoke_copied && !strcmp(ui->smoke_copied, "readme.txt"));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_EXTRACT_SELECTED) && ui->exit_code == 0);
    GUI_CHECK(gui_file_exists(unpacked, "readme.txt") && !gui_file_exists(unpacked, "folder/hello.txt"));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_EXTRACT) && ui->exit_code == 0 && gui_file_exists(unpacked, "folder/hello.txt"));
    GUI_CHECK(gui_menu(ui, XFU_SHELL_REVEAL_OUTPUT) && ui->smoke_revealed && strstr(ui->smoke_revealed, ".unp"));
    /* While an operation runs only Cancel and harmless commands are left. */
    set_busy(ui, 1);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_CANCEL, 0) == 1 && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_OPEN, 0) == 0 &&
              xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_OPTIONS, 0) == 0 && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_RECENT_FIRST, 0) == 0);
    set_busy(ui, 0);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_OPEN, 0) == 1);
    /* Exit, last. */
    ui->running = 1;
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_QUIT, 1) == 1);
    GUI_CHECK(gui_pump(ui) && ui->closing && !ui->running);
    return 1;
}

static int gui_shortcuts(ui_state *ui, const char *archive)
{
    ui->smoke_choice = archive;
    GUI_CHECK(gui_key(ui, "o", 1, 0) && ui->exit_code == 0 && xxwidgets_archivebrowser_count(ui->members) == 3);
    GUI_CHECK(gui_key(ui, "t", 1, 0) && ui->exit_code == 0);
    GUI_CHECK(gui_key(ui, "l", 1, 0) && ui->log_visible && gui_key(ui, "l", 1, 0) && !ui->log_visible);
    GUI_CHECK(gui_select(ui, "readme.txt") && gui_key(ui, "C", 1, 1) && ui->smoke_copied && !strcmp(ui->smoke_copied, "readme.txt"));
    /* A plain letter is no command. */
    GUI_CHECK(gui_key(ui, "t", 0, 0) && ui->exit_code == -1);
    {
        /* Ctrl of shortcuts.ini is Command, in every spelling it allows. */
        static const char *const written[][2] = {{"Ctrl+O", "Cmd+O"}, {"ctrl+o", "Cmd+o"}, {"Shift+Control+E", "Shift+Cmd+E"}, {"Alt + CTRL + X", "Alt +Cmd+ X"},
                                                 {"F5", "F5"}, {"Cmd+Ctrl+F", "Cmd+Ctrl+F"}, {"Ctrl+Comma", "Cmd+Comma"}};
        char text[128];
        size_t i;
        for (i = 0; i < sizeof(written) / sizeof(written[0]); ++i) GUI_CHECK(command_sequence(written[i][0], text, sizeof(text)) && !strcmp(text, written[i][1]));
        GUI_CHECK(!command_sequence("Ctrl+O", text, 6));
    }
    {
        /* A key the user chose replaces the standard one, in the menu too;
         * without one the command has none; and the standard keys return. */
        GUI_CHECK(xxwidgets_window_shortcut_count(ui->window) == UI_SHORTCUT_COUNT);
        GUI_CHECK(save_setting_text(ui, UI_SETTING_SHORTCUTS "log", "Cmd+K") && save_setting_text(ui, UI_SETTING_SHORTCUTS "refresh", "None"));
        GUI_CHECK(load_shortcuts(ui) && install_native_shortcuts(ui) && gui_settle(ui));
        GUI_CHECK(!strcmp(xxwidgets_shortcut_set_key(&ui->shortcuts, XFU_SHELL_LOG), "Cmd+K") && xxwidgets_window_shortcut_count(ui->window) == UI_SHORTCUT_COUNT - 1);
        GUI_CHECK(gui_key(ui, "k", 1, 0) && ui->log_visible && gui_key(ui, "k", 1, 0) && !ui->log_visible);
        GUI_CHECK(gui_key(ui, "l", 1, 0) && !ui->log_visible);
        GUI_CHECK(save_setting_text(ui, UI_SETTING_SHORTCUTS "log", "") && save_setting_text(ui, UI_SETTING_SHORTCUTS "refresh", ""));
        GUI_CHECK(load_shortcuts(ui) && install_native_shortcuts(ui) && gui_settle(ui));
        GUI_CHECK(gui_key(ui, "l", 1, 0) && ui->log_visible && gui_key(ui, "l", 1, 0) && !ui->log_visible);
    }
    return 1;
}

static int gui_recent(ui_state *ui, const char *archive)
{
    char other[PATH_MAX], list[PATH_MAX], *absolute;
    xxwidgets_recent_files *saved = NULL;
    snprintf(other, sizeof(other), "%s.second.zip", archive);
    snprintf(list, sizeof(list), "%s.recent.txt", archive);
    GUI_CHECK((ui->recent_path = copy_text(list)) != NULL);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_RECENT_FIRST, 0) == -1 && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_RECENT_CLEAR, 0) == 0);
    GUI_CHECK(gui_open(ui, archive) && gui_open(ui, other) && xxwidgets_recent_files_count(ui->recent) == 2);
    absolute = realpath(other, NULL);
    GUI_CHECK(absolute && !strcmp(xxwidgets_recent_files_get(ui->recent, 0), absolute));
    free(absolute);
    /* The older one opens and moves to the top, listed once. */
    GUI_CHECK(gui_menu(ui, XFU_SHELL_RECENT_FIRST + 1) && ui->exit_code == 0 && xxwidgets_recent_files_count(ui->recent) == 2);
    absolute = realpath(archive, NULL);
    GUI_CHECK(absolute && !strcmp(xxwidgets_recent_files_get(ui->recent, 0), absolute) && gui_text_is(ui->archive_path, absolute));
    free(absolute);
    /* It is in the file another window or the next start reads. */
    GUI_CHECK(xxwidgets_recent_files_create(0, &saved) == XXWIDGETS_OK && xxwidgets_recent_files_load(saved, list) == XXWIDGETS_OK);
    GUI_CHECK(xxwidgets_recent_files_count(saved) == 2);
    xxwidgets_recent_files_destroy(saved);
    /* A file that is gone leaves the list, and the open archive stays. */
    GUI_CHECK(remove(other) == 0 && gui_menu(ui, XFU_SHELL_RECENT_FIRST + 1) && ui->exit_code == -1);
    GUI_CHECK(xxwidgets_recent_files_count(ui->recent) == 1 && xxwidgets_archivebrowser_count(ui->members) == 3);
    /* A failed open is not remembered. */
    GUI_CHECK(!gui_open(ui, other) && xxwidgets_recent_files_count(ui->recent) == 1);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_RECENT_CLEAR) && xxwidgets_recent_files_count(ui->recent) == 0);
    GUI_CHECK(xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_RECENT_FIRST, 0) == -1);
    return 1;
}

typedef struct gui_dialog {
    const char *title, *press; /* Expected window title; caption of the button to press, NULL to close. */
    int toggle;                /* Pages whose checkboxes are all clicked before pressing. */
    int seen, valid, clicked;
} gui_dialog;

static int gui_drive_dialog(xxwidgets_widget *window, void *user)
{
    gui_dialog *dialog = (gui_dialog *)user;
    xxwidgets_widget *child, *button = NULL;
    size_t i;
    char *title = widget_text(window);
    if (!dialog->seen++) dialog->valid = title && strstr(title, dialog->title) != NULL;
    free(title);
    if (!dialog->press) return 1;
    if (dialog->toggle) {
        /* One page a turn, chosen in the list as a user would. */
        int page = --dialog->toggle;
        for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i)
            if (xxwidgets_widget_kind(child) == XXWIDGETS_LISTBOX && xxwidgets_widget_select(child, page) != XXWIDGETS_OK) dialog->valid = 0;
        for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i)
            if (xxwidgets_widget_kind(child) == XXWIDGETS_CHECKBOX && xxwidgets_widget_is_visible(child)) {
                if (xxwidgets_widget_click(child) != XXWIDGETS_OK) dialog->valid = 0;
                ++dialog->clicked;
            }
        return 0;
    }
    for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i) {
        if (xxwidgets_widget_kind(child) == XXWIDGETS_BUTTON && gui_text_is(child, dialog->press)) button = child;
    }
    if (button && xxwidgets_widget_click(button) == XXWIDGETS_OK) return 0;
    dialog->valid = 0;
    return 1;
}

/* Options: the second choice of every list on the first pages, then OK. */
static int gui_drive_choices(xxwidgets_widget *window, void *user)
{
    gui_dialog *dialog = (gui_dialog *)user;
    xxwidgets_widget *child, *button = NULL;
    size_t i;
    if (!dialog->seen++) dialog->valid = 1;
    if (dialog->toggle) {
        int page = --dialog->toggle;
        for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i)
            if (xxwidgets_widget_kind(child) == XXWIDGETS_LISTBOX && xxwidgets_widget_select(child, page) != XXWIDGETS_OK) dialog->valid = 0;
        for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i)
            if (page < UI_PAGE_FORMS && xxwidgets_widget_kind(child) == XXWIDGETS_COMBOBOX && xxwidgets_widget_is_visible(child)) {
                if (xxwidgets_widget_select(child, 1) != XXWIDGETS_OK) dialog->valid = 0;
                ++dialog->clicked;
            }
        return 0;
    }
    for (i = 0; (child = xxwidgets_widget_child(window, i)) != NULL; ++i)
        if (xxwidgets_widget_kind(child) == XXWIDGETS_BUTTON && gui_text_is(child, dialog->press)) button = child;
    if (button && xxwidgets_widget_click(button) == XXWIDGETS_OK) return 0;
    dialog->valid = 0;
    return 1;
}

static int gui_options(ui_state *ui, const char *archive)
{
    gui_dialog dialog = {"Options", "OK", UI_PAGE_COUNT, 0, 0, 0};
    xxwidgets_font_options fonts;
    const char *labels[UI_LANGUAGE_CAPACITY], *codes[UI_LANGUAGE_CAPACITY];
    char text[64];
    double cell = ui->cell_height;
    int selected = -1;
    size_t i, count;
    GUI_CHECK(gui_open(ui, archive));
    GUI_CHECK(xxwidgets_recent_files_limit(ui->recent) == 10 && ui->size_units == 0 && !xfu_native_shell_smoke_on_top(ui->window));
    GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, gui_drive_choices, &dialog) == XXWIDGETS_OK);
    GUI_CHECK(gui_menu(ui, XFU_SHELL_OPTIONS) && dialog.seen && dialog.valid);
    GUI_CHECK(dialog.clicked == 4); /* Recent archives, file sizes, colors, language. */
    GUI_CHECK(setting_choice(ui, UI_SETTING_STYLE, 3) == 1 && save_setting_choice(ui, UI_SETTING_STYLE, 0));
    GUI_CHECK(xxwidgets_recent_files_limit(ui->recent) == 5 && xxwidgets_recent_files_count(ui->recent) == 1 && ui->size_units == 1);
    GUI_CHECK(setting_text(ui, UI_SETTING_LANGUAGE, text, sizeof(text)) && !strcmp(text, "English"));
    ui->size_units = 2;
    readable_size(ui, 1536, text, sizeof(text));
    GUI_CHECK(!strcmp(text, "1.5 KB"));
    /* The languages: the system's, English and every catalog in the bundle. */
    count = language_choices("ru", labels, codes, &selected);
    GUI_CHECK(count == 25 && !strcmp(codes[selected], "ru"));
    /* Above other windows, and back. */
    GUI_CHECK(xxwidgets_settings_set_bool(ui->settings, UI_SETTING_ON_TOP, 1) == XXWIDGETS_OK);
    apply_window_options(ui);
    GUI_CHECK(xfu_native_shell_smoke_on_top(ui->window));
    GUI_CHECK(xxwidgets_settings_set_bool(ui->settings, UI_SETTING_ON_TOP, 0) == XXWIDGETS_OK);
    apply_window_options(ui);
    GUI_CHECK(!xfu_native_shell_smoke_on_top(ui->window));
    /* Fonts: saved, read back, and the window follows a larger one. */
    strcpy(ui->fonts.fonts[XXWIDGETS_FONT_CONTROLS].family, "Helvetica, Neue");
    ui->fonts.fonts[XXWIDGETS_FONT_TABLE_VIEWS].bold = 1;
    fonts = ui->fonts;
    GUI_CHECK(save_fonts(ui));
    load_fonts(ui);
    GUI_CHECK(fonts_equal(&fonts, &ui->fonts));
    (void)xxwidgets_font_options_init(&ui->fonts);
    ui->fonts.fonts[XXWIDGETS_FONT_CONTROLS].point_size = 18;
    GUI_CHECK(apply_fonts(ui) && gui_settle(ui) && ui->cell_height > cell * 1.1);
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code == 0);
    (void)xxwidgets_font_options_init(&ui->fonts);
    GUI_CHECK(apply_fonts(ui) && save_fonts(ui) && gui_settle(ui) && ui->cell_height > cell * 0.9 && ui->cell_height < cell * 1.1);
    for (i = 0; i < XXWIDGETS_FONT_ROLE_COUNT; ++i) {
        static const char *const roles[XXWIDGETS_FONT_ROLE_COUNT] = {"Controls", "Tables", "Trees", "Text", "Hex", "Disasm"};
        snprintf(text, sizeof(text), UI_SETTING_FONT "%s", roles[i]);
        GUI_CHECK(!xx_settings_get(ui->settings, text));
    }
    /* A damaged font setting is ignored. */
    GUI_CHECK(save_setting_text(ui, UI_SETTING_FONT "Controls", "900,1,0,Arial"));
    load_fonts(ui);
    GUI_CHECK(!ui->fonts.fonts[XXWIDGETS_FONT_CONTROLS].family[0]);
    return 1;
}

/* Run with --translation: the captions are the catalog's, and none is cut. */
static int gui_language(ui_state *ui, const char *archive)
{
    xxwidgets_widget *shown[] = {ui->open, ui->extract, ui->test, ui->copy_path, ui->info, ui->type_label, ui->advanced, ui->force,
                                 ui->password_label, ui->get_password, ui->log_toggle, ui->cancel};
    size_t i;
    int fits = 1;
    GUI_CHECK(gui_open(ui, archive));
    GUI_CHECK(gui_text_is(ui->open, XXTR("Open")) && gui_text_is(ui->status, XXTR("Archive opened.")));
    GUI_CHECK(gui_text_is(ui->extract, XXTR("Extract")) && strcmp(XXTR("Extract"), "Extract"));
    GUI_CHECK(xfu_native_shell_smoke_has_menu(ui->shell, XXTR("Tools")));
    for (i = 0; i < 5; ++i)
        GUI_CHECK(xfu_native_shell_smoke_heading(ui->members, (int)i, xxwidgets_archivebrowser_column_title(ui->members, (size_t)i)));
    for (i = 0; i < sizeof(shown) / sizeof(shown[0]); ++i) {
        int missing = xxwidgets_widget_is_visible(shown[i]) ? xfu_native_shell_smoke_cut(shown[i]) : 0;
        if (missing) {
            char *caption = widget_text(shown[i]);
            fprintf(stderr, "cut by %d points: \"%s\"\n", missing, caption ? caption : "");
            free(caption);
            fits = 0;
        }
    }
    GUI_CHECK(fits);
    return 1;
}

static int gui_dialogs(ui_state *ui, const char *archive)
{
    gui_dialog dialogs[] = {{"About XFileUnpacker", NULL, 0, 0, 0, 0},
                            {"Shortcuts Editor", "Cancel", 0, 0, 0, 0},
                            {"Supported file types", "Close", 0, 0, 0, 0},
                            {"Information", "Close", 0, 0, 0, 0},
                            {"Options", "Cancel", UI_PAGE_FORMS, 0, 0, 0},
                            {"Options", "OK", UI_PAGE_FORMS, 0, 0, 0}};
    static const int actions[] = {XFU_SHELL_ABOUT, XFU_SHELL_SHORTCUTS, XFU_SHELL_FORMATS, XFU_SHELL_INFO, XFU_SHELL_OPTIONS, XFU_SHELL_OPTIONS};
    size_t i, option;
    char *program = xxwidgets_context_program(), caption[128];
    xxwidgets_context_config entry = context_entry(program, caption, sizeof(caption));
    int registered = -1;
    GUI_CHECK(program && gui_open(ui, archive));
    for (i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        GUI_CHECK(xxwidgets_app_set_modal_poll(ui->app, gui_drive_dialog, &dialogs[i]) == XXWIDGETS_OK);
        /* Until Options is accepted, every option has its default. */
        for (option = 0; option < UI_OPTION_COUNT; ++option)
            GUI_CHECK(xxwidgets_settings_get_bool(ui->settings, ui_options[option].key, ui_options[option].fallback) == ui_options[option].fallback);
        GUI_CHECK(!ui->advanced_visible);
        GUI_CHECK(xxwidgets_context_is_registered(&entry, &registered) == XXWIDGETS_OK && !registered);
        GUI_CHECK(gui_menu(ui, actions[i]));
        if (actions[i] == XFU_SHELL_OPTIONS) GUI_CHECK(dialogs[i].clicked == (int)UI_OPTION_COUNT + 1); /* And the context menu. */
        if (!dialogs[i].seen || !dialogs[i].valid) fprintf(stderr, "dialog \"%s\": seen %d\n", dialogs[i].title, dialogs[i].seen);
        GUI_CHECK(dialogs[i].seen && dialogs[i].valid);
        GUI_CHECK(xxwidgets_widget_is_enabled(ui->window) && xfu_native_shell_smoke_menu(ui->shell, XFU_SHELL_OPEN, 0) == 1);
    }
    /* Only the accepted Options changed the setting. */
    for (option = 0; option < UI_OPTION_COUNT; ++option)
        GUI_CHECK(xxwidgets_settings_get_bool(ui->settings, ui_options[option].key, ui_options[option].fallback) == !ui_options[option].fallback);
    GUI_CHECK(ui->advanced_visible && ui->log_visible && !ui->force_enabled);
    /* The entry in the context menu of files: added, and removed by a second change. */
    GUI_CHECK(xxwidgets_context_is_registered(&entry, &registered) == XXWIDGETS_OK && registered);
    for (option = 0; option < 2; ++option) {
        dialogs[i - 1].seen = dialogs[i - 1].clicked = 0;
        dialogs[i - 1].toggle = UI_PAGE_FORMS;
        GUI_CHECK(gui_menu(ui, XFU_SHELL_OPTIONS) && dialogs[i - 1].valid);
        GUI_CHECK(xxwidgets_context_is_registered(&entry, &registered) == XXWIDGETS_OK && registered == (int)option);
    }
    GUI_CHECK(xxwidgets_context_set_enabled(&entry, 0) == XXWIDGETS_OK);
    free(program);
    /* The changed options do what they say. Not remembered: */
    GUI_CHECK(xxwidgets_recent_files_count(ui->recent) == 1);
    xxwidgets_recent_files_clear(ui->recent);
    GUI_CHECK(gui_open(ui, archive) && !xxwidgets_recent_files_count(ui->recent));
    /* The log stays closed on failure: */
    GUI_CHECK(gui_menu(ui, XFU_SHELL_LOG) && !ui->log_visible);
    GUI_CHECK(!gui_open(ui, "/nonexistent/missing.zip") && !ui->log_visible);
    /* A folder is asked for, and shown afterwards: */
    GUI_CHECK(gui_open(ui, archive));
    {
        char folder[PATH_MAX];
        snprintf(folder, sizeof(folder), "%s.chosen", archive);
        ui->smoke_choice = folder;
        GUI_CHECK(gui_click(ui, ui->extract) && ui->exit_code == 0 && gui_file_exists(folder, "readme.txt"));
        GUI_CHECK(ui->smoke_revealed && !strcmp(ui->smoke_revealed, folder));
        ui->smoke_choice = NULL;
    }
    return 1;
}

static int gui_context(ui_state *ui, const char *archive)
{
    const char *items[XFU_SHELL_ARCHIVE_MENU_MAX];
    xfu_shell_action actions[XFU_SHELL_ARCHIVE_MENU_MAX];
    xxwidgets_event event = {.type = XXWIDGETS_EVENT_CONTEXT_MENU, .widget = ui->members, .x = 20, .y = 30};
    size_t count;
    count = xfu_native_shell_archive_menu_items(ui->shell, ui->members, 0, items, actions);
    GUI_CHECK(count > 0 && count <= XFU_SHELL_ARCHIVE_MENU_MAX && actions[0] == XFU_SHELL_OPEN && !strcmp(items[2], "~Extract entire archive..."));
    GUI_CHECK(gui_open(ui, archive) && gui_select(ui, "readme.txt"));
    count = xfu_native_shell_archive_menu_items(ui->shell, ui->members, 0, items, actions);
    GUI_CHECK(count <= XFU_SHELL_ARCHIVE_MENU_MAX && actions[0] == XFU_SHELL_INFO && !strcmp(items[2], "Extract entire archive...") &&
              !strcmp(items[3], "Extract only selected..."));
    count = xfu_native_shell_archive_menu_items(ui->shell, ui->members, 1, items, actions);
    GUI_CHECK(!strcmp(items[2], "~Extract entire archive...") && !strcmp(items[count - 1], "~Refresh"));
    GUI_CHECK(gui_select(ui, "folder/"));
    count = xfu_native_shell_archive_menu_items(ui->shell, ui->members, 0, items, actions);
    GUI_CHECK(count <= XFU_SHELL_ARCHIVE_MENU_MAX && actions[0] == XFU_SHELL_ENTER_FOLDER);
    on_event(ui->app, &event, ui);
    GUI_CHECK(ui->context_pending && ui->context_x == 20 && ui->context_y == 30);
    ui->context_pending = 0;
    return 1;
}

static int gui_drop(ui_state *ui, const char *archive)
{
    const char *paths[] = {archive};
    xxwidgets_event event = {.type = XXWIDGETS_EVENT_DROP_FILES, .widget = ui->window, .paths = paths, .path_count = 1};
    on_event(ui->app, &event, ui);
    GUI_CHECK(gui_settle(ui) && ui->exit_code == 0 && xxwidgets_archivebrowser_count(ui->members) == 3 && gui_text_is(ui->archive_path, archive));
    return 1;
}

static int gui_errors(ui_state *ui, const char *archive)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s.missing", archive);
    GUI_CHECK(!gui_open(ui, path) && ui->exit_code > 0 && ui->log_visible && xxwidgets_widget_is_visible(ui->log));
    GUI_CHECK(!xxwidgets_widget_is_enabled(ui->extract) && !xxwidgets_widget_is_enabled(ui->test));
    /* The window goes on working. */
    GUI_CHECK(gui_open(ui, archive) && xxwidgets_widget_is_enabled(ui->extract) && xxwidgets_archivebrowser_count(ui->members) == 3);
    return 1;
}

/* The archive's password is "secret". */
static int gui_password(ui_state *ui, const char *archive)
{
    GUI_CHECK(gui_open(ui, archive) && ui->archive_encrypted && gui_text_has(ui->status, "[Encrypted]"));
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code > 0);
    GUI_CHECK(xxwidgets_widget_set_text(ui->password, "wrong") == XXWIDGETS_OK);
    password_edited(ui);
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code > 0);
    GUI_CHECK(xxwidgets_widget_set_text(ui->password, "secret") == XXWIDGETS_OK);
    password_edited(ui);
    GUI_CHECK(gui_click(ui, ui->test) && ui->exit_code == 0);
    return 1;
}

/* Any archive xfu made: opened, tested and extracted with the toolbar.
 * tests/test_gui_archives_macos.py compares the files that come out. */
static int gui_archive(ui_state *ui, const char *archive)
{
    GUI_CHECK(gui_open(ui, archive) && gui_text_has(ui->status, "Archive opened."));
    GUI_CHECK(xxwidgets_archivebrowser_count(ui->members) > 0 && xxwidgets_archivebrowser_visible_count(ui->members) > 0);
    GUI_CHECK(!xfu_native_shell_smoke_hint(ui->shell));
    GUI_CHECK(xxwidgets_widget_is_enabled(ui->test) && gui_click(ui, ui->test) && ui->exit_code == 0 && gui_text_has(ui->status, "Test passed."));
    GUI_CHECK(xxwidgets_widget_is_enabled(ui->extract) && gui_click(ui, ui->extract) && ui->exit_code == 0 && gui_text_has(ui->status, "Extract"));
    GUI_CHECK(ui->last_output && access(ui->last_output, F_OK) == 0);
    return 1;
}

static int smoke_gui(ui_state *ui, const char *archive)
{
    static const struct {
        const char *name;
        int (*run)(ui_state *ui, const char *archive);
    } checks[] = {{"layout", gui_layout}, {"toolbar", gui_toolbar},     {"fields", gui_fields}, {"members", gui_members},
                  {"menu", gui_menu_bar}, {"shortcuts", gui_shortcuts}, {"recent", gui_recent}, {"dialogs", gui_dialogs}, {"options", gui_options}, {"language", gui_language},
                  {"context", gui_context}, {"drop", gui_drop},         {"errors", gui_errors}, {"password", gui_password},
                  {"archive", gui_archive}};
    size_t i;
    char home[PATH_MAX];
    /* What the checks add to the system's menus stays beside the test files. */
    snprintf(home, sizeof(home), "%s.home", archive);
    GUI_CHECK((mkdir(home, 0755) == 0 || errno == EEXIST) && setenv("HOME", home, 1) == 0);
    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); ++i)
        if (!strcmp(ui->gui_smoke, checks[i].name)) {
            GUI_CHECK(xxwidgets_widget_set_text(ui->archive_path, "") == XXWIDGETS_OK && xxwidgets_widget_set_visible(ui->window, 1) == XXWIDGETS_OK);
            GUI_CHECK(gui_settle(ui));
            return checks[i].run(ui, archive);
        }
    fprintf(stderr, "Unknown GUI smoke check: %s\n", ui->gui_smoke);
    return 0;
}
