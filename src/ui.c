/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "ui.h"
#include "core.h"
#include "app_icon.h"
#include "../assets/icons/xfileunpacker_rgba.h"
#include "metadata.h"
#include "information.h"
#include <xxwidgets/xxwidgets_context_options.h>
#include <xxwidgets/xxwidgets_tr.h>
#include "supported_types.h"
#include "xxfclib/formats/xx_format.h"
#include "xxwidgets/xxwidgets_settings.h"
#include "xxwidgets/xxwidgets_options_pages.h"
#include "xxwidgets/xxwidgets_combobox.h"
#include "xxwidgets/xxwidgets_process.h"
#include "xxfclib/global/xx_settings_global.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include "native_shell.h"
typedef CRITICAL_SECTION ui_mutex;
typedef HANDLE ui_thread;
#else
#include <pthread.h>
#include <time.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <strings.h>
#include "native_shell.h"
#endif
typedef pthread_mutex_t ui_mutex;
typedef pthread_t ui_thread;
#endif

/* The desktop shell (menus, picture toolbar) of native_shell.h exists here;
 * other systems show the classic form. */
#if defined(_WIN32) || defined(__APPLE__)
#define XFU_DESKTOP_SHELL 1
#endif

#define UI_PENDING_LOGS 512
#define UI_DISPLAY_LOGS 1000
#define UI_SETTING_ADVANCED "UI/Advanced"
#define UI_SETTING_LOG "UI/OperationLog"
#define UI_SETTING_FORCE "UI/Force"
#define UI_SETTING_EXTRACT_BESIDE "UI/ExtractBesideArchive"
#define UI_SETTING_AUTOFILL "UI/AutofillPassword"
#define UI_SETTING_LOG_ON_ERROR "UI/LogOnError"
#define UI_SETTING_SHOW_FOLDER "UI/ShowExtractedFolder"
#define UI_SETTING_RECENT "UI/RememberRecent"
#define UI_SETTING_RECENT_LIMIT "UI/RecentLimit"
#define UI_SETTING_ON_TOP "UI/StayOnTop"
#define UI_SETTING_KEEP_SIZE "UI/RememberWindowSize"
#define UI_SETTING_WINDOW_SIZE "UI/WindowSize"
#define UI_SETTING_SIZE_UNITS "UI/SizeUnits"
#define UI_SETTING_LANGUAGE "UI/Language"
#define UI_SETTING_FONT "UI/Font/" /* Followed by the role. */
#define UI_SETTING_STYLE "UI/Style"
#define UI_SETTING_SHORTCUTS "UI/Shortcuts/" /* Followed by the command. */
#define UI_SHORTCUT_COUNT 13
#define UI_CATALOG_PREFIX "xfileunpacker_"

typedef struct ui_job {
    xfu_request request;
    char *archive_path, *output_dir, *password;
    char *retrieve_member_name;
    size_t retrieve_member;
    uint64_t retrieve_revision;
    int retrieve_password;
    size_t *selected_records;
    ui_mutex mutex;
    ui_thread thread;
    int thread_started, done, result, cancel_requested, memory_error;
    int read_all; /* The run read every member (walk_end). */
    xx_pd_struct worker_progress, progress_snapshot;
    int overall_level, worker_stopped;
    uint64_t progress_published;
    int smoke_progress_delay, smoke_progress_paused, smoke_progress_shown;
    char *logs[UI_PENDING_LOGS];
    size_t log_first, log_count;
    size_t logs_dropped;      /* Pending lines pushed out before the UI took them. */
    uint64_t logs_drained_at; /* progress_clock() of the last drain in the dialog loop. */
    uint64_t completed, total;
    char *current_name;
    int progress_changed;
    int not_archive; /* The input is not an archive (not_archive callback). */
    xx_file_type_t not_archive_type;
    int bar_percent; /* The main bar while the job runs (UI thread only). */
    /* The status line while the job runs (UI thread only): the member the
     * read path named last, whether it has counted members yet, and the
     * percent of the bytes read that the line shows (-1: none); the member
     * count it showed last, and since when (progress_clock). */
    char *status_name;
    int status_counted, status_percent;
    uint64_t status_completed, status_since;
    xfu_entry *entries;
    size_t entry_count, entry_capacity;
    /* The first member the folder view cannot show, escaped as the log
     * escapes it (entries hold the member view's form; see populate_members). */
    char *unsafe_name;
    xx_unpack_handle_t *file_types;
    xx_unpack_handle_t selected_type;
    size_t type_count;
    int have_file_types;
    int types_published; /* Detected types the UI has not shown yet (under mutex). */
    int encryption_detected;
    xfu_encryption_status encryption_blocked; /* Coalesced under mutex. */
} ui_job;

typedef struct ui_state {
    xxwidgets_app *app;
    xxwidgets_about_dialog *about;
    xx_settings *settings, *previous_settings;
    xxwidgets_backend backend;
    xxwidgets_widget *window, *archive_label, *archive_path, *archive_browse;
    xxwidgets_widget *output_label, *output_dir;
    xxwidgets_widget *password_label, *password, *get_password;
    xxwidgets_widget *type_label, *file_type;
    xxwidgets_widget *open, *extract, *test, *cancel, *quit;
    xxwidgets_widget *copy_path, *info, *log_toggle, *advanced, *force, *details, *options, *about_button, *formats_button;
    xxwidgets_widget *members_label, *members, *metadata;
    xxwidgets_widget *progress, *status, *log_label, *log, *help;
    ui_job *job;
    xfu_entry *listed_entries;
    size_t listed_count;
    /* Listed entry of each archive browser source index, or NULL when the
     * browser holds every listed entry (see populate_members). */
    size_t *browser_sources;
    size_t browser_count;
    char *file_types_path, *pending_type_path;
    char *members_archive; /* Archive the members view lists, or NULL. */
    char *password_archive, *password_listed_archive;
    char *automatic_password, *automatic_password_display;
    int password_manual, password_updating;
    int pending_password_retrieval;
    uint64_t password_archive_revision;
    int retrieve_smoke_click;
    size_t retrieve_smoke_member;
    xx_unpack_handle_t selected_type;
    xx_unpack_handle_t startup_handle;
    int startup_handle_pending;
    size_t file_type_count;            /* Entries in the Unpack list. */
    xx_unpack_handle_t *offered_types; /* Dynamically sized unpack-handle list. */
    int type_chosen;                   /* selected_type was picked from the list for file_types_path. */
    int selected_not_archive;          /* The last run read file_types_path as selected_type: no archive. */
    xx_unpack_handle_t members_type;   /* Type the members view was listed as. */
    xfu_command pending_command;
    int pending_extract_selected;
    int type_smoke, type_smoke_stage;
    int password_smoke, password_smoke_stage;
    const char *password_smoke_expected;
    int progress_smoke, progress_smoke_shown, progress_smoke_cancelled;
    int archive_encrypted, encryption_smoke;
    unsigned encryption_notices;
    uint64_t progress_smoke_started;
    const char *translation; /* --translation's catalog. */
    size_t translation_line; /* Where that catalog is damaged. */
    int translated, translation_failed, translation_missing;
    xxwidgets_font_options fonts;
#ifdef XFU_DESKTOP_SHELL
    xxwidgets_shortcut_set shortcuts;
    xxwidgets_shortcut_command shortcut_commands[UI_SHORTCUT_COUNT]; /* With the standard keys below. */
    char standard_keys[UI_SHORTCUT_COUNT][128];
#endif
    size_t options_page;
    int size_units; /* 0 as the system's file manager, 1 decimal, 2 binary. */
    int running, closing, smoke, exit_code, columns, rows, layout_ready, log_visible, busy, advanced_visible, force_enabled, options_requested, about_requested,
        formats_requested, browse_requested;
    xxwidgets_widget *busy_focus;    /* Control that started the running operation. */
    int window_columns, window_rows; /* Window size in cells last laid out for. */
#ifdef __APPLE__
    double cell_width, cell_height;
    xxwidgets_recent_files *recent;
    char *recent_path; /* Where the list is kept; NULL keeps it in memory. */
    const char *gui_smoke, *smoke_choice; /* The running check; the path its file choosers return. */
    char *smoke_copied, *smoke_revealed;
    int hint_shown;
    char *last_output; /* Folder of the last extraction, for Show extracted files. */
    xxwidgets_widget *smoke_dialog; /* The open modal window, seen by the poll. */
#elif defined(_WIN32)
    int cell_width, cell_height;
#endif
#ifdef XFU_DESKTOP_SHELL
    xfu_native_shell *shell;
    xfu_shell_action pending_action;
    int context_pending, context_x, context_y;
#endif
} ui_state;

static inline bool handle_equal(xx_unpack_handle_t a, xx_unpack_handle_t b)
{
    return a.type == b.type && a.carrier == b.carrier;
}

static void layout(ui_state *ui, int columns, int rows);
static void resize_native(ui_state *ui);
#ifdef __APPLE__
static void remember_recent(ui_state *ui, const char *path);
#endif
static void report(xxwidgets_backend backend, const char *message, int error);
static const char *command_name(xfu_command command);
static void cancel_job(ui_state *ui);
static int drive_progress_smoke(ui_state *ui);
static int smoke_password_listing(ui_state *ui);
static int select_source_member(ui_state *ui, size_t source);
static int finish_password_retrieval(ui_state *ui, const ui_job *job);
static void smoke_retrieval_finished(ui_state *ui, const ui_job *job, int result);
static void on_event(xxwidgets_app *app, const xxwidgets_event *event, void *user);
static int browsable_path(const char *path, int is_directory);
static int smoke_encryption(ui_state *ui);
#ifdef __APPLE__
static int queue_password_retrieval(ui_state *ui);
#endif

static void encryption_smoke_trace(const char *format, ...)
{
    char message[512];
    const char *path = getenv("XFU_ENCRYPTION_SMOKE_LOG");
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    fprintf(stderr, "Encryption UI smoke: %s\n", message);
    fflush(stderr);
    if (path && path[0]) {
        FILE *file = fopen(path, "ab");
        if (file) {
            fprintf(file, "%s\n", message);
            fclose(file);
        }
    }
}

static uint64_t progress_clock(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec now = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
}

static int create_about(ui_state *ui)
{
    char version[96];
    if (xxwidgets_about_dialog_create(&ui->about) != XXWIDGETS_OK) return 0;
    snprintf(version, sizeof(version), XXTRF("Version %s"), XFILEUNPACKER_VERSION);
#define ABOUT(field, text)                                                                     \
    do {                                                                                       \
        if (xxwidgets_about_dialog_set_text(ui->about, field, text) != XXWIDGETS_OK) return 0; \
    } while (0)
    ABOUT(XXWIDGETS_ABOUT_TITLE, XXTR("About XFileUnpacker"));
    ABOUT(XXWIDGETS_ABOUT_PROGRAM_NAME, "XFileUnpacker");
    ABOUT(XXWIDGETS_ABOUT_VERSION, version);
    ABOUT(XXWIDGETS_ABOUT_DESCRIPTION, XXTR("Archive browser and unpacker.\nConsole, desktop and terminal interfaces."));
    ABOUT(XXWIDGETS_ABOUT_COPYRIGHT, "Copyright (c) 2026 hors <horsicq@gmail.com>");
    ABOUT(XXWIDGETS_ABOUT_WEBSITE, "https://github.com/horsicq");
    ABOUT(XXWIDGETS_ABOUT_LICENSE, XXTR("MIT License"));
    ABOUT(XXWIDGETS_ABOUT_CREDITS, XXTR("Built with xxwidgets and xxfclib.\nSee the distributed licenses for third-party components."));
#undef ABOUT
    return xxwidgets_about_dialog_set_image(ui->about, xfu_icon_rgba, XFU_ICON_WIDTH, XFU_ICON_HEIGHT, XFU_ICON_WIDTH * 4) == XXWIDGETS_OK;
}

static int desktop_shell(const ui_state *ui)
{
#ifdef XFU_DESKTOP_SHELL
    return ui->backend == XXWIDGETS_BACKEND_NATIVE;
#else
    (void)ui;
    return 0;
#endif
}

static char *copy_text(const char *text)
{
    size_t length = strlen(text ? text : "") + 1;
    char *result = (char *)malloc(length);
    if (result) memcpy(result, text ? text : "", length);
    return result;
}

static void free_password(char *text)
{
    if (text) {
        volatile unsigned char *wipe = (volatile unsigned char *)text;
        size_t length = strlen(text);
        while (length--) *wipe++ = 0;
        free(text);
    }
}

/* Whether the well-formed UTF-8 sequence of count bytes at input is a format
 * character (Unicode Cf: the bidirectional controls U+061C, U+200E, U+200F,
 * U+202A-U+202E and U+2066-U+2069, U+00AD, U+200B, U+FEFF, the tags
 * U+E0001 and U+E0020-U+E007F, those of an emoji flag too), a line or
 * paragraph separator (U+2028, U+2029), or another code point that draws
 * nothing (U+034F, the Hangul fillers U+115F, U+1160, U+3164 and U+FFA0,
 * U+17B4, U+17B5, and the unassigned default-ignorable ones): able to show a
 * name reversed, on two lines, or the same as another. U+200C and U+200D
 * stay: scripts and emoji need them; the variation selectors are
 * hidden_selector's. As cli.c's. */
static int format_control(const unsigned char *input, size_t count)
{
    static const unsigned long ranges[][2] = {{0x00AD, 0x00AD},   {0x034F, 0x034F},   {0x0600, 0x0605},   {0x061C, 0x061C},   {0x06DD, 0x06DD},   {0x070F, 0x070F},
                                              {0x0890, 0x0891},   {0x08E2, 0x08E2},   {0x115F, 0x1160},   {0x17B4, 0x17B5},   {0x180E, 0x180E},   {0x200B, 0x200B},
                                              {0x200E, 0x200F},   {0x2028, 0x202E},   {0x2060, 0x206F},   {0x3164, 0x3164},   {0xFEFF, 0xFEFF},   {0xFFA0, 0xFFA0},
                                              {0xFFF0, 0xFFFB},   {0x110BD, 0x110BD}, {0x110CD, 0x110CD}, {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A},
                                              {0xE0000, 0xE00FF}, {0xE01F0, 0xE0FFF}};
    unsigned long c;
    size_t i;
    if (count == 2) c = (unsigned long)(input[0] & 0x1f) << 6 | (input[1] & 0x3f);
    else if (count == 3) c = (unsigned long)(input[0] & 0x0f) << 12 | (unsigned long)(input[1] & 0x3f) << 6 | (input[2] & 0x3f);
    else if (count == 4) c = (unsigned long)(input[0] & 0x07) << 18 | (unsigned long)(input[1] & 0x3f) << 12 | (unsigned long)(input[2] & 0x3f) << 6 | (input[3] & 0x3f);
    else return 0;
    for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]); ++i)
        if (c >= ranges[i][0] && c <= ranges[i][1]) return 1;
    return 0;
}

/* The code point of the well-formed UTF-8 sequence of count bytes at input. */
static unsigned long code_point(const unsigned char *input, size_t count)
{
    if (count == 2) return (unsigned long)(input[0] & 0x1f) << 6 | (input[1] & 0x3f);
    if (count == 3) return (unsigned long)(input[0] & 0x0f) << 12 | (unsigned long)(input[1] & 0x3f) << 6 | (input[2] & 0x3f);
    if (count == 4) return (unsigned long)(input[0] & 0x07) << 18 | (unsigned long)(input[1] & 0x3f) << 12 | (unsigned long)(input[2] & 0x3f) << 6 | (input[3] & 0x3f);
    return input[0];
}

/* Whether the well-formed UTF-8 sequence of count bytes at input, of
 * remaining bytes, is a variation selector (U+FE00-U+FE0F, U+E0100-U+E01EF,
 * the Mongolian U+180B-U+180D and U+180F) that draws nothing after previous,
 * the code point before it (0 for none), and so could hide a difference. One
 * stays only after a base it applies to: U+FE0E and U+FE0F after an emoji or
 * a symbol with an emoji form, or between a keycap's 0-9, # or * and U+20E3;
 * U+FE00-U+FE02 and U+E0100-U+E01EF after a CJK ideograph; the Mongolian ones
 * after a Mongolian letter. As cli.c's. */
static int hidden_selector(unsigned long previous, const unsigned char *input, size_t count, size_t remaining)
{
    static const unsigned long emoji[][2] = {{0x00A9, 0x00A9}, {0x00AE, 0x00AE}, {0x203C, 0x203C}, {0x2049, 0x2049},  {0x2122, 0x2122}, {0x2139, 0x2139},
                                             {0x2194, 0x2199}, {0x21A9, 0x21AA}, {0x231A, 0x231B}, {0x2328, 0x2328},  {0x23CF, 0x23CF}, {0x23E9, 0x23FA},
                                             {0x24C2, 0x24C2}, {0x25AA, 0x25AB}, {0x25B6, 0x25B6}, {0x25C0, 0x25C0},  {0x25FB, 0x25FE}, {0x2600, 0x27BF},
                                             {0x2934, 0x2935}, {0x2B05, 0x2B07}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50},  {0x2B55, 0x2B55}, {0x3030, 0x3030},
                                             {0x303D, 0x303D}, {0x3297, 0x3297}, {0x3299, 0x3299}, {0x1F000, 0x1FAFF}};
    static const unsigned long ideographs[][2] = {{0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xF900, 0xFAFF}, {0x20000, 0x3FFFF}};
    unsigned long c = count >= 3 ? code_point(input, count) : 0;
    size_t i;
    if ((c >= 0x180B && c <= 0x180D) || c == 0x180F) return previous < 0x1820 || previous > 0x18AA;
    if (c == 0xFE0E || c == 0xFE0F) {
        if ((previous >= '0' && previous <= '9') || previous == '#' || previous == '*') return remaining < 6 || input[3] != 0xe2 || input[4] != 0x83 || input[5] != 0xa3;
        for (i = 0; i < sizeof(emoji) / sizeof(emoji[0]); ++i)
            if (previous >= emoji[i][0] && previous <= emoji[i][1]) return 0;
        return 1;
    }
    if ((c >= 0xFE00 && c <= 0xFE02) || (c >= 0xE0100 && c <= 0xE01EF)) {
        for (i = 0; i < sizeof(ideographs) / sizeof(ideographs[0]); ++i)
            if (previous >= ideographs[i][0] && previous <= ideographs[i][1]) return 0;
        return 1;
    }
    return c >= 0xFE03 && c <= 0xFE0D;
}

/* Some legacy archives store byte names in an unspecified DOS code page.
 * Preserve Unicode text; show undecodable bytes visibly without guessing a
 * code page. Display names never feed back into extraction or source paths. */
static char *display_text_impl(const char *text, int member_path)
{
    const unsigned char *input = (const unsigned char *)(text ? text : "");
    const char hex[] = "0123456789ABCDEF";
    size_t remaining = strlen((const char *)input), position = 0;
    unsigned long previous = 0;
    char *result;
    if (remaining > (SIZE_MAX - 1) / 4) return NULL;
    result = (char *)malloc(remaining * 4 + 1);
    if (!result) return NULL;
    while (remaining) {
        size_t count = 0, i;
        if (input[0] >= 32 && input[0] < 127) count = 1;
        else if (input[0] >= 0xc2 && input[0] <= 0xdf) count = 2;
        else if (input[0] >= 0xe0 && input[0] <= 0xef) count = 3;
        else if (input[0] >= 0xf0 && input[0] <= 0xf4) count = 4;
        if (count > remaining) count = 0;
        for (i = 1; count && i < count; ++i)
            if ((input[i] & 0xc0) != 0x80) count = 0;
        /* Overlong forms, surrogates, beyond U+10FFFF, and the C1 controls
         * (U+0080-009F), which a terminal would act on. */
        if (count > 1 && ((input[0] == 0xc2 && input[1] < 0xa0) || (input[0] == 0xe0 && input[1] < 0xa0) || (input[0] == 0xed && input[1] >= 0xa0) ||
                          (input[0] == 0xf0 && input[1] < 0x90) || (input[0] == 0xf4 && input[1] >= 0x90)))
            count = 0;
        /* Format controls and hidden variation selectors are escaped, each
         * of their bytes like a control's. */
        if (format_control(input, count) || hidden_selector(previous, input, count, remaining)) count = 0;
        if (count) {
            if (member_path == 2 && input[0] == '\\') result[position++] = '\\';
            previous = code_point(input, count);
            memcpy(result + position, input, count);
            position += count;
            input += count;
            remaining -= count;
        } else {
            if (member_path == 1) {
                /* Backslash escapes would become archive folder separators. */
                result[position++] = '[';
                result[position++] = hex[input[0] >> 4];
                result[position++] = hex[input[0] & 15];
                result[position++] = ']';
            } else {
                result[position++] = '\\';
                result[position++] = 'x';
                result[position++] = hex[input[0] >> 4];
                result[position++] = hex[input[0] & 15];
            }
            previous = 0;
            ++input;
            --remaining;
        }
    }
    result[position] = '\0';
    return result;
}

/* Whether text is well-formed UTF-8 (control characters allowed), as the
 * text of a field must be. */
static int utf8_text(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        size_t count = *p < 0x80 ? 1 : *p >= 0xc2 && *p <= 0xdf ? 2 : *p >= 0xe0 && *p <= 0xef ? 3 : *p >= 0xf0 && *p <= 0xf4 ? 4 : 0, i;
        if (!count) return 0;
        for (i = 1; i < count; ++i)
            if ((p[i] & 0xc0) != 0x80) return 0;
        if (count > 1 && ((p[0] == 0xe0 && p[1] < 0xa0) || (p[0] == 0xed && p[1] >= 0xa0) || (p[0] == 0xf0 && p[1] < 0x90) || (p[0] == 0xf4 && p[1] >= 0x90))) return 0;
        p += count;
    }
    return 1;
}

static char *display_text(const char *text)
{
    return display_text_impl(text, 0);
}

static char *display_member_text(const char *text)
{
    return display_text_impl(text, 1);
}

static void mutex_lock(ui_mutex *mutex)
{
#ifdef _WIN32
    EnterCriticalSection(mutex);
#else
    pthread_mutex_lock(mutex);
#endif
}

static void mutex_unlock(ui_mutex *mutex)
{
#ifdef _WIN32
    LeaveCriticalSection(mutex);
#else
    pthread_mutex_unlock(mutex);
#endif
}

static int mutex_init(ui_mutex *mutex)
{
#ifdef _WIN32
    InitializeCriticalSection(mutex);
    return 1;
#else
    return pthread_mutex_init(mutex, NULL) == 0;
#endif
}

static void mutex_destroy(ui_mutex *mutex)
{
#ifdef _WIN32
    DeleteCriticalSection(mutex);
#else
    pthread_mutex_destroy(mutex);
#endif
}

static void free_entries(xfu_entry *entries, size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i) {
        free((char *)entries[i].name);
        free_password((char *)entries[i].embedded_password);
        xfu_free_properties((xfu_property *)entries[i].properties, entries[i].property_count);
    }
    free(entries);
}

static void job_log(void *user, bool error, const char *line)
{
    ui_job *job = (ui_job *)user;
    char *copy = display_text(line);
    size_t position;
    (void)error; /* Keep the sample's informational and diagnostic lines intact. */
    if (!copy) return;
    mutex_lock(&job->mutex);
    if (job->log_count == UI_PENDING_LOGS) {
        free(job->logs[job->log_first]);
        job->log_first = (job->log_first + 1) % UI_PENDING_LOGS;
        --job->log_count;
        ++job->logs_dropped;
    }
    position = (job->log_first + job->log_count) % UI_PENDING_LOGS;
    job->logs[position] = copy;
    ++job->log_count;
    mutex_unlock(&job->mutex);
}

static void job_entry(void *user, const xfu_entry *entry)
{
    ui_job *job = (ui_job *)user;
    char *name, *password = NULL;
    xfu_entry *grown;
    size_t capacity;
    xfu_property *properties = NULL;
    size_t i;
    if (job->memory_error) return;
    name = display_member_text(entry->name);
    if (!name) {
        job->memory_error = 1;
        return;
    }
    /* Without it (out of memory) the note names the member view's form. */
    if (!job->unsafe_name && !browsable_path(entry->name, entry->is_directory)) job->unsafe_name = display_text(entry->name);
    if (entry->embedded_password) {
        password = copy_text(entry->embedded_password);
        if (!password) {
            free(name);
            job->memory_error = 1;
            return;
        }
    }
    if (entry->property_count) {
        if (entry->property_count > SIZE_MAX / sizeof(*properties)) {
            free_password(password);
            free(name);
            job->memory_error = 1;
            return;
        }
        properties = (xfu_property *)calloc(entry->property_count, sizeof(*properties));
        if (!properties) {
            free_password(password);
            free(name);
            job->memory_error = 1;
            return;
        }
        for (i = 0; i < entry->property_count; ++i) {
            properties[i].name = display_member_text(entry->properties[i].name);
            properties[i].value = display_text(entry->properties[i].value);
            if (!properties[i].name || !properties[i].value) {
                xfu_free_properties(properties, entry->property_count);
                free_password(password);
                free(name);
                job->memory_error = 1;
                return;
            }
        }
    }
    if (job->entry_count == job->entry_capacity) {
        capacity = job->entry_capacity ? job->entry_capacity * 2 : 128;
        if (capacity > SIZE_MAX / sizeof(*grown)) {
            xfu_free_properties(properties, entry->property_count);
            free_password(password);
            free(name);
            job->memory_error = 1;
            return;
        }
        grown = (xfu_entry *)realloc(job->entries, capacity * sizeof(*grown));
        if (!grown) {
            xfu_free_properties(properties, entry->property_count);
            free_password(password);
            free(name);
            job->memory_error = 1;
            return;
        }
        job->entries = grown;
        job->entry_capacity = capacity;
    }
    job->entries[job->entry_count] = *entry;
    job->entries[job->entry_count].properties = properties;
    job->entries[job->entry_count].embedded_password = password;
    job->entries[job->entry_count].failure = NULL; /* Borrowed: not kept. */
    job->entries[job->entry_count++].name = name;
}

static void job_progress(void *user, uint64_t completed, uint64_t total, const char *name)
{
    ui_job *job = (ui_job *)user;
    /* A call without a name (a read path counting between members, or a
     * pass over the whole stream) keeps the member shown last. */
    char *copy = name ? display_text(name) : NULL;
    /* Only the worker touches this monitor. Its observer publishes a copy. */
    if (job->overall_level >= 0) {
        xx_pd_record *record = &job->worker_progress.records[job->overall_level];
        record->total = total;
        /* The end of a long name (the member) stays, cut at a whole character. */
        if (name || !record->status[0]) xxwidgets_process_status_tail(record->status, sizeof(record->status), copy && copy[0] ? copy : XXTR("Archive members"));
        xx_pd_set_current(&job->worker_progress, job->overall_level, completed);
    }
    mutex_lock(&job->mutex);
    job->completed = completed;
    job->total = total;
    if (name) {
        free(job->current_name);
        job->current_name = copy;
    }
    job->progress_changed = 1;
    mutex_unlock(&job->mutex);
}

static bool job_cancelled(void *user)
{
    ui_job *job = (ui_job *)user;
    int cancelled;
    mutex_lock(&job->mutex);
    cancelled = job->cancel_requested;
    mutex_unlock(&job->mutex);
    return cancelled || job->memory_error;
}

static void job_unpack_handle_types(void *user, const xx_unpack_handle_t *types, size_t count, xx_unpack_handle_t selected)
{
    ui_job *job = (ui_job *)user;
    xx_unpack_handle_t *copy = NULL;
    if (count > INT_MAX || count > SIZE_MAX / sizeof(*copy) || (count && !types)) {
        mutex_lock(&job->mutex);
        job->memory_error = 1;
        mutex_unlock(&job->mutex);
        return;
    }
    if (count) {
        copy = (xx_unpack_handle_t *)malloc(count * sizeof(*copy));
        if (copy) memcpy(copy, types, count * sizeof(*copy));
    }
    mutex_lock(&job->mutex);
    if (count && !copy) job->memory_error = 1;
    else {
        free(job->file_types);
        job->file_types = copy;
        job->type_count = count;
        job->selected_type = selected;
        job->have_file_types = 1;
        job->types_published = 1;
    }
    mutex_unlock(&job->mutex);
}

static void job_walk_end(void *user, bool complete)
{
    ((ui_job *)user)->read_all = complete;
}

/* Read by the UI after the worker has been joined. */
static void job_not_archive(void *user, xx_file_type_t type)
{
    ui_job *job = (ui_job *)user;
    job->not_archive = 1;
    job->not_archive_type = type;
}

static void job_encryption(void *user, xfu_encryption_status status, const char *member_name)
{
    ui_job *job = (ui_job *)user;
    (void)member_name; /* One archive notice; no borrowed member string retained. */
    mutex_lock(&job->mutex);
    job->encryption_detected = 1;
    if (status == XFU_ENCRYPTION_PASSWORD_REQUIRED || status == XFU_ENCRYPTION_PASSWORD_REJECTED) job->encryption_blocked = status;
    mutex_unlock(&job->mutex);
}

static bool job_observe_progress(const xx_pd_struct *progress, void *user)
{
    ui_job *job = (ui_job *)user;
    uint64_t now = progress_clock();
    int pause = job->smoke_progress_delay > 1 && !job->smoke_progress_paused && progress->records[1].is_busy;
    /* Decoder stop checks can be very frequent. Publish/poll at most every
     * 30 ms; the cached stop belongs exclusively to this worker thread. */
    if (!pause && now - job->progress_published < 30) return job->worker_stopped != 0;
    job->progress_published = now;
    mutex_lock(&job->mutex);
    job->progress_snapshot = *progress;
    job->worker_stopped = job->cancel_requested || job->memory_error;
    mutex_unlock(&job->mutex);
    if (pause) {
        /* The explicit integration-test flag slows an active decoder on its
         * worker thread. The real modal loop must remain responsive. */
        job->smoke_progress_paused = 1;
        while (progress_clock() - now < 8000) {
            int shown, stopped;
            mutex_lock(&job->mutex);
            shown = job->smoke_progress_shown;
            stopped = job->cancel_requested || job->memory_error;
            mutex_unlock(&job->mutex);
            if (stopped || (job->smoke_progress_delay == 2 && shown)) break;
#ifdef _WIN32
            Sleep(10);
#else
            struct timespec delay = {0, 10000000};
            nanosleep(&delay, NULL);
#endif
        }
        job->worker_stopped = job_cancelled(job);
    }
    return job->worker_stopped != 0;
}

static int populate_file_types(ui_state *ui, const ui_job *job);
static void keep_offered_types(const ui_state *ui, ui_job *job);
static void append_log_line(ui_state *ui, const char *line);

/* Moves the worker's pending log lines into the Operation log, from the main
 * loop and from the progress dialog's (Extract runs there); lines it had to
 * push out first are counted, not lost silently. Read the job's done flag
 * before this: once it is set, every line is already pending. */
static void drain_logs(ui_state *ui, ui_job *job)
{
    char *lines[UI_PENDING_LOGS];
    size_t i, count, dropped;
    mutex_lock(&job->mutex);
    count = job->log_count;
    for (i = 0; i < count; ++i) lines[i] = job->logs[(job->log_first + i) % UI_PENDING_LOGS];
    job->log_first = job->log_count = 0;
    dropped = job->logs_dropped;
    job->logs_dropped = 0;
    mutex_unlock(&job->mutex);
    if (dropped) {
        char notice[256];
        snprintf(notice, sizeof(notice), XXTRN("%zu log line not shown (logged faster than displayed).", "%zu log lines not shown (logged faster than displayed).", dropped), dropped);
        append_log_line(ui, notice);
    }
    for (i = 0; i < count; ++i) {
        append_log_line(ui, lines[i]);
        free(lines[i]);
    }
    /* The newest line selected once, not after every line. */
    if (dropped || count) xxwidgets_widget_set_value(ui->log, (int)xxwidgets_listbox_count(ui->log) - 1);
}

/* The file types the worker detected, shown while the job still runs instead
 * of the placeholder; the end of the job shows them again (a password
 * retrieval only then). */
static void show_detected_types(ui_state *ui, ui_job *job)
{
    ui_job detected = {0};
    int published;
    mutex_lock(&job->mutex);
    published = job->types_published;
    if (published && job->type_count) {
        detected.file_types = (xx_unpack_handle_t *)malloc(job->type_count * sizeof(*detected.file_types));
        if (!detected.file_types) {
            job->memory_error = 1;
            published = 0;
        } else memcpy(detected.file_types, job->file_types, job->type_count * sizeof(*detected.file_types));
    }
    if (published) {
        detected.type_count = job->type_count;
        detected.selected_type = job->selected_type;
    }
    job->types_published = 0;
    mutex_unlock(&job->mutex);
    if (published && !job->retrieve_password) {
        detected.archive_path = job->archive_path;
        detected.request.handle = job->request.handle;
        keep_offered_types(ui, &detected);
        if (detected.memory_error || !populate_file_types(ui, &detected)) {
            mutex_lock(&job->mutex);
            job->memory_error = 1;
            mutex_unlock(&job->mutex);
        }
    }
    free(detected.file_types);
}

static xxwidgets_status job_dialog_update(void *user, int stop, xx_pd_struct *progress, int *finished)
{
    ui_state *ui = (ui_state *)user;
    ui_job *job = ui->job;
    mutex_lock(&job->mutex);
    if (stop || ui->closing) job->cancel_requested = 1;
    *progress = job->progress_snapshot;
    progress->is_stop = progress->is_stop || job->cancel_requested;
    *finished = job->done;
    mutex_unlock(&job->mutex);
    /* Extract runs inside this dialog's loop, where drain_job does not: a few
     * times a second, as each line costs a row in the toolkit's list, and a
     * fast job would keep the UI thread busy; lines pushed out meanwhile are
     * counted. drain_job takes the rest when the job ends. */
    if (progress_clock() - job->logs_drained_at >= 250) {
        drain_logs(ui, job);
        job->logs_drained_at = progress_clock();
    }
    show_detected_types(ui, job);
    if (ui->progress_smoke && !drive_progress_smoke(ui)) return XXWIDGETS_PLATFORM_ERROR;
    return XXWIDGETS_OK;
}

#ifdef _WIN32
static DWORD WINAPI job_worker(LPVOID parameter)
#else
static void *job_worker(void *parameter)
#endif
{
    ui_job *job = (ui_job *)parameter;
    xx_pd_observer previous = xx_pd_set_observer(&job->worker_progress, job_observe_progress, job);
    int result, level;
    level = xx_pd_enter_level(&job->worker_progress, 0, command_name(job->request.command));
    /* Under the lock: the UI reads it with the snapshots (stream_permille). */
    mutex_lock(&job->mutex);
    job->overall_level = level;
    mutex_unlock(&job->mutex);
    result = xfu_run(&job->request);
    if (job->memory_error) {
        job_log(job, true, "Out of memory while collecting archive members.");
        result = 2;
    }
    xx_pd_leave_level(&job->worker_progress, job->overall_level);
    xx_pd_set_observer(previous.progress, previous.callback, previous.user_data);
    mutex_lock(&job->mutex);
    job->progress_snapshot = job->worker_progress;
    job->result = result;
    job->done = 1;
    mutex_unlock(&job->mutex);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

static void job_join(ui_job *job)
{
    if (!job->thread_started) return;
#ifdef _WIN32
    WaitForSingleObject(job->thread, INFINITE);
    CloseHandle(job->thread);
#else
    pthread_join(job->thread, NULL);
#endif
    job->thread_started = 0;
}

static void job_destroy(ui_job *job)
{
    size_t i;
    if (!job) return;
    job_join(job);
    free(job->selected_records);
    free(job->file_types);
    free(job->archive_path);
    free(job->output_dir);
    free_password(job->password);
    free(job->retrieve_member_name);
    free(job->current_name);
    free(job->status_name);
    free(job->unsafe_name);
    for (i = 0; i < job->log_count; ++i) free(job->logs[(job->log_first + i) % UI_PENDING_LOGS]);
    free_entries(job->entries, job->entry_count);
    mutex_destroy(&job->mutex);
    free(job);
}

static char *widget_text(xxwidgets_widget *widget)
{
    char *result;
    size_t size = 0;
    xxwidgets_status status = xxwidgets_widget_get_text(widget, NULL, 0, &size);
    if (status != XXWIDGETS_OK && status != XXWIDGETS_BUFFER_TOO_SMALL) return NULL;
    result = (char *)malloc(size);
    if (result && xxwidgets_widget_get_text(widget, result, size, NULL) != XXWIDGETS_OK) {
        free(result);
        result = NULL;
    }
    return result;
}

static void show_status(ui_state *ui, const char *message);

/* Options > "Extract into <archive>.unp next to the archive": put that folder
 * in the output field. Returns 1 when the setting is on and the field was set. */
static int set_beside_output(ui_state *ui)
{
    char *archive, *target = NULL;
    int done = 0;
    if (!xxwidgets_settings_get_bool(ui->settings, UI_SETTING_EXTRACT_BESIDE, 1)) return 0;
    archive = widget_text(ui->archive_path);
    if (archive && archive[0]) target = xfu_output_beside_archive(archive);
    if (target && xxwidgets_widget_set_text(ui->output_dir, target) == XXWIDGETS_OK) done = 1;
    else show_status(ui, XXTR("Cannot choose a folder next to this archive."));
    free(target);
    free(archive);
    return done;
}

static void show_status(ui_state *ui, const char *message)
{
    const char *format = XXTRF("[Encrypted] %s");
    size_t capacity;
    char *marked;
    if (!ui->archive_encrypted) {
        xxwidgets_widget_set_text(ui->status, message);
        return;
    }
    capacity = strlen(format) + strlen(message) + 1;
    marked = (char *)malloc(capacity);
    if (!marked) return;
    snprintf(marked, capacity, format, message);
    xxwidgets_widget_set_text(ui->status, marked);
    free(marked);
}

static void set_encryption_marker(ui_state *ui, int encrypted)
{
    ui->archive_encrypted = encrypted;
    xxwidgets_widget_set_text(ui->members_label, encrypted ? XXTR("Archive members (encrypted)") : XXTR("Archive members"));
}

/* Called only on the UI thread after the worker and its progress dialog have
 * finished. The existing editor remains the sole password input; no retry is
 * started implicitly and hundreds of encrypted members produce one notice. */
static int show_encryption_notice(ui_state *ui, xfu_encryption_status status)
{
    const char *title = XXTR("Encrypted archive");
    const char *message =
        status == XFU_ENCRYPTION_PASSWORD_REJECTED
            ? XXTR("This archive contains encrypted files. The supplied password could not unlock the archive or selected files.\n\n"
                   "Check the password in the Password field, then try again. Damaged encrypted data can also cause this failure.")
        : status == XFU_ENCRYPTION_PASSWORD_REQUIRED
            ? XXTR("This archive is encrypted. A password is required to open the archive or selected files.\n\n"
                   "Enter the password in the Password field, then try the operation again.")
            : XXTR("Files in this archive are encrypted.\n\n"
                   "Enter a password in the Password field before testing or extracting them.");
    int okay = 1;
    if (ui->closing) return 1;
    if (ui->encryption_smoke) encryption_smoke_trace("opening notice status=%d native=%d job=%p busy=%d", (int)status, desktop_shell(ui), (void *)ui->job, ui->busy);
    ++ui->encryption_notices;
#ifdef _WIN32
    if (desktop_shell(ui)) {
        wchar_t wide[1024], caption[128];
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, message, -1, wide, 1024) ||
            !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title, -1, caption, 128))
            okay = 0;
        else {
            okay = MessageBoxW((HWND)xxwidgets_widget_native_handle(ui->window), wide, caption, MB_OK | MB_ICONINFORMATION) != 0;
        }
    } else
#endif
        okay = xxwidgets_text_dialog(ui->window, title, message) == XXWIDGETS_OK;
    if (!okay) show_status(ui, XXTR("Encrypted archive: enter a password; the notice could not be displayed."));
    if (!ui->closing && xxwidgets_widget_focus(ui->password) != XXWIDGETS_OK) okay = 0;
    if (ui->encryption_smoke) encryption_smoke_trace("notice returned okay=%d focus=%d", okay, xxwidgets_widget_has_focus(ui->password));
    return okay;
}

/* A single-line editor cannot preserve embedded controls. Keep the raw
 * automatic credential separately; only its visible representation is escaped.
 * User edits, including literal backslashes, always become literal passwords. */
static char *password_display(const char *password, int *escaped)
{
    char *text = display_text(password);
    if (!text) return NULL;
    *escaped = strcmp(text, password) != 0;
    if (*escaped) {
        free_password(text);
        /* Escape literal backslashes too when this value needs an escaped
         * representation, keeping controls/invalid UTF-8 unambiguous. */
        text = display_text_impl(password, 2);
    }
    return text;
}

static int set_automatic_password(ui_state *ui, const char *password)
{
    char *raw = NULL, *display = NULL;
    int escaped = 0;
    if (ui->password_manual) return 1;
    if (password) {
        raw = copy_text(password);
        display = password_display(password, &escaped);
        if (!raw || !display) {
            free_password(raw);
            free_password(display);
            return 0;
        }
    }
    ui->password_updating = 1;
    if (xxwidgets_widget_set_text(ui->password, display ? display : "") != XXWIDGETS_OK) {
        ui->password_updating = 0;
        free_password(raw);
        free_password(display);
        return 0;
    }
    ui->password_updating = 0;
    free_password(ui->automatic_password);
    free_password(ui->automatic_password_display);
    ui->automatic_password = raw;
    ui->automatic_password_display = display;
    xxwidgets_widget_set_text(ui->password_label, escaped ? XXTR("Password (escaped):") : XXTR("Password:"));
    return 1;
}

static void password_edited(ui_state *ui)
{
    if (ui->password_updating) return;
    ui->password_manual = 1;
    free_password(ui->automatic_password);
    free_password(ui->automatic_password_display);
    ui->automatic_password = ui->automatic_password_display = NULL;
    xxwidgets_widget_set_text(ui->password_label, XXTR("Password:"));
}

static int password_archive_changed(ui_state *ui, const char *archive)
{
    char *path;
    if (ui->password_archive && !strcmp(ui->password_archive, archive)) return 1;
    path = copy_text(archive);
    if (!path) return 0;
    if (!set_automatic_password(ui, NULL)) {
        free(path);
        return 0;
    }
    free(ui->password_archive);
    ui->password_archive = path;
    free(ui->password_listed_archive);
    ui->password_listed_archive = NULL;
    set_encryption_marker(ui, 0);
    show_status(ui, desktop_shell(ui) && !archive[0] ? XXTR("Open an archive or drop it here.") : XXTR("Ready."));
    xxwidgets_widget_set_text(ui->metadata, desktop_shell(ui) ? "" : XXTR("No member selected."));
    ++ui->password_archive_revision;
    return 1;
}

static int password_snapshot(ui_state *ui, char **password)
{
    char *field = widget_text(ui->password);
    *password = NULL;
    if (!field) return 0;
    if (ui->automatic_password && ui->automatic_password_display && !strcmp(field, ui->automatic_password_display)) {
        *password = copy_text(ui->automatic_password);
        free_password(field);
        return *password != NULL;
    }
    if (ui->password_manual || field[0]) {
        *password = field;
        return 1;
    }
    free_password(field);
    return 1;
}

static void autofill_selected_password(ui_state *ui, size_t index)
{
    if (xxwidgets_settings_get_bool(ui->settings, UI_SETTING_AUTOFILL, 1) && !(ui->job && ui->job->retrieve_password) && !ui->password_manual && index < ui->listed_count && ui->password_listed_archive && ui->password_archive &&
        !strcmp(ui->password_listed_archive, ui->password_archive) && ui->listed_entries[index].embedded_password &&
        !set_automatic_password(ui, ui->listed_entries[index].embedded_password))
        show_status(ui, XXTR("Cannot display the recovered password."));
}

static int autofill_listing_password(ui_state *ui, const ui_job *job)
{
    char *path = NULL;
    size_t i;
    if (job->result == 0 && ui->password_archive && !strcmp(ui->password_archive, job->archive_path)) {
        path = copy_text(job->archive_path);
        if (!path) return 0;
    }
    free(ui->password_listed_archive);
    ui->password_listed_archive = path;
    if (job->retrieve_password) return 1;
    if (!ui->password_manual) {
        const char *first = NULL;
        for (i = 0; path && xxwidgets_settings_get_bool(ui->settings, UI_SETTING_AUTOFILL, 1) && i < ui->listed_count; ++i)
            if (ui->listed_entries[i].embedded_password) {
                first = ui->listed_entries[i].embedded_password;
                break;
            }
        return set_automatic_password(ui, first);
    }
    return 1;
}

/* Adds a line, keeping the display limit; the caller selects the newest. */
static void append_log_line(ui_state *ui, const char *line)
{
    if (xxwidgets_listbox_count(ui->log) >= UI_DISPLAY_LOGS) {
        xxwidgets_listbox_clear(ui->log);
        xxwidgets_listbox_add(ui->log, XXTR("Earlier log lines discarded (1000-line display limit)."));
    }
    xxwidgets_listbox_add(ui->log, line);
}

static void append_log(ui_state *ui, const char *line)
{
    append_log_line(ui, line);
    xxwidgets_widget_set_value(ui->log, (int)xxwidgets_listbox_count(ui->log) - 1);
}

/* Extract and Test require a detected unpack handle and a usable reader. */
static int archive_actions(const ui_state *ui)
{
    return ui->file_type_count && ui->selected_type.type != XX_FILE_TYPE_UNKNOWN && !ui->selected_not_archive;
}

static void set_busy(ui_state *ui, int busy)
{
    /* About, Options and File types are modal: opened during an operation they
     * would stop its progress display and keep Cancel out of reach. */
    xxwidgets_widget *controls[] = {ui->archive_path, ui->archive_browse, ui->output_dir, ui->open,         ui->extract,       ui->test,
                                    ui->password,     ui->get_password,   ui->options,    ui->about_button, ui->formats_button};
    size_t i;
    int cancel_focused = 0;
    /* A backend moves focus off a control it disables. Cancel is enabled
     * first, so focus can land there and never fall through to Quit, where
     * the terminal UI's next Enter would end the program. */
    if (busy) xxwidgets_widget_set_enabled(ui->cancel, 1);
    for (i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) xxwidgets_widget_set_enabled(controls[i], !busy);
    xxwidgets_widget_set_enabled(ui->file_type, !busy && ui->file_type_count != 0);
    xxwidgets_widget_set_enabled(ui->extract, !busy && archive_actions(ui));
    xxwidgets_widget_set_enabled(ui->test, !busy && archive_actions(ui));
    /* Asked before Cancel is disabled, which moves focus off it. -1: unknown. */
    if (!busy) cancel_focused = xxwidgets_widget_has_focus(ui->cancel);
    if (!busy) xxwidgets_widget_set_enabled(ui->cancel, 0);
    ui->busy = busy;
    if (!ui->smoke && ui->layout_ready && !desktop_shell(ui)) {
        /* Keyboard users keep their place: Cancel while working, then the
         * control that started the operation, or the Archive field. Focus the
         * user moved elsewhere during the operation stays where it is. */
        if (busy) xxwidgets_widget_focus(ui->cancel);
        else if (cancel_focused != 0 && (!ui->busy_focus || xxwidgets_widget_focus(ui->busy_focus) != XXWIDGETS_OK)) xxwidgets_widget_focus(ui->archive_path);
        if (!busy) ui->busy_focus = NULL;
    }
#ifdef XFU_DESKTOP_SHELL
    xfu_native_shell_set_busy(ui->shell, busy);
    xfu_native_shell_set_archive_enabled(ui->shell, archive_actions(ui));
#endif
    if (desktop_shell(ui) && ui->layout_ready) layout(ui, ui->columns, ui->rows);
}

static const char *command_name(xfu_command command)
{
    switch (command) {
        case XFU_COMMAND_LIST: return XXTR("Listing");
        case XFU_COMMAND_EXTRACT: return XXTR("Extracting");
        case XFU_COMMAND_TEST: return XXTR("Testing");
        default: return XXTR("Working");
    }
}

static const char *command_started(xfu_command command)
{
    switch (command) {
        case XFU_COMMAND_LIST: return XXTR("Listing archive...");
        case XFU_COMMAND_EXTRACT: return XXTR("Extracting archive...");
        case XFU_COMMAND_TEST: return XXTR("Testing archive...");
        default: return XXTR("Working...");
    }
}

static void update_details(ui_state *ui, size_t index)
{
    size_t i;
    xxwidgets_listbox_clear(ui->details);
    if (!ui->advanced_visible || index >= ui->listed_count) return;
    if (ui->listed_entries[index].is_encrypted) xxwidgets_listbox_add(ui->details, XXTR("Encryption: Encrypted"));
    for (i = 0; i < ui->listed_entries[index].property_count; ++i) {
        const xfu_property *property = &ui->listed_entries[index].properties[i];
        size_t length = strlen(property->name) + strlen(property->value) + 3;
        char *line = (char *)malloc(length);
        if (!line) return;
        snprintf(line, length, "%s: %s", property->name, property->value);
        xxwidgets_listbox_add(ui->details, line);
        free(line);
    }
}

/* The listed entry an archive browser source index stands for: the browser
 * holds only the members it can show. SIZE_MAX for none. */
static size_t browser_listed(const ui_state *ui, size_t source)
{
    if (!ui->browser_sources || source == SIZE_MAX) return source;
    return source < ui->browser_count ? ui->browser_sources[source] : SIZE_MAX;
}

/* "6 bytes", "12.3 KB": counted as the system's file manager counts. */
static void readable_size(const ui_state *ui, uint64_t size, char *text, size_t capacity)
{
    static const char *const units[] = {XXTR_NOOP("KB"), XXTR_NOOP("MB"), XXTR_NOOP("GB"), XXTR_NOOP("TB"), XXTR_NOOP("PB"), XXTR_NOOP("EB")};
#ifdef __APPLE__
    const double step = ui->size_units == 2 ? 1024 : 1000;
#else
    const double step = ui->size_units == 1 ? 1000 : 1024;
#endif
    double value = (double)size;
    size_t unit = 0;
    if (value < step) {
        snprintf(text, capacity, XXTRN("%u byte", "%u bytes", size), (unsigned)size);
        return;
    }
    /* 999.96 KB would be shown as "1000.0 KB": that is 1.0 MB. */
    for (value /= step; value >= step - 0.05 && unit + 1 < sizeof(units) / sizeof(units[0]); value /= step) ++unit;
    snprintf(text, capacity, "%.1f %s", value, XXTR(units[unit]));
}

static void update_metadata(ui_state *ui)
{
    size_t index = SIZE_MAX;
    xxwidgets_archive_entry entry;
    char *message;
    size_t capacity;
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        xxwidgets_archive_browser_entry member;
        size_t selected_count = xxwidgets_archivebrowser_selection_count(ui->members);
        char size[96], packed[160] = "";
        if (xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) != XXWIDGETS_OK || !member.path) {
            char count[128];
            size_t visible = xxwidgets_archivebrowser_visible_count(ui->members);
            if (visible || ui->listed_count) snprintf(count, sizeof(count), XXTRN("%zu item", "%zu items", visible), visible);
            else count[0] = 0;
            xxwidgets_widget_set_text(ui->metadata, count);
            update_details(ui, SIZE_MAX);
            return;
        }
        index = browser_listed(ui, index);
        autofill_selected_password(ui, index);
        if (member.flags & XXWIDGETS_ARCHIVE_SIZE_KNOWN) readable_size(ui, member.size, size, sizeof(size));
        else snprintf(size, sizeof(size), "%s", XXTR("size unknown"));
        if (member.flags & XXWIDGETS_ARCHIVE_PACKED_SIZE_KNOWN) {
            char amount[96];
            readable_size(ui, member.packed_size, amount, sizeof(amount));
            snprintf(packed, sizeof(packed), XXTRF(" (%s packed)"), amount);
        }
        capacity = strlen(member.path) + 512;
        message = (char *)malloc(capacity);
        if (!message) return;
        if (selected_count > 1)
            snprintf(message, capacity, XXTRF("%zu of %zu items selected"), selected_count, xxwidgets_archivebrowser_visible_count(ui->members));
        else
            snprintf(message, capacity, "%s, %s%s%s", member.path, member.is_directory ? XXTR("folder") : size, member.is_directory ? "" : packed,
                     index < ui->listed_count && ui->listed_entries[index].is_encrypted ? XXTR(", encrypted") : "");
        xxwidgets_widget_set_text(ui->metadata, message);
        update_details(ui, index);
        free(message);
        return;
    }
    if (xxwidgets_archiveview_get_selection(ui->members, &index, &entry) != XXWIDGETS_OK || index == SIZE_MAX) {
        xxwidgets_widget_set_text(ui->metadata, XXTR("No member selected."));
        update_details(ui, SIZE_MAX);
        return;
    }
    autofill_selected_password(ui, index);
    capacity = strlen(entry.path) + 640;
    message = (char *)malloc(capacity);
    if (!message) return;
    if (index < ui->listed_count) {
        const xfu_entry *details = &ui->listed_entries[index];
        char packed[96], unpacked[96];
        if (details->packed_size < 0) snprintf(packed, sizeof(packed), "%s", XXTR("unknown"));
        else snprintf(packed, sizeof(packed), "%" PRId64, details->packed_size);
        if (details->unpacked_size < 0) snprintf(unpacked, sizeof(unpacked), "%s", XXTR("unknown"));
        else snprintf(unpacked, sizeof(unpacked), "%" PRId64, details->unpacked_size);
        snprintf(message, capacity, XXTRF("%s%s | %s | packed: %s; size: %s bytes"), details->is_encrypted ? XXTR("Encrypted | ") : "", details->name,
                 details->is_directory ? XXTR("directory") : XXTR("file"), packed, unpacked);
    } else {
        snprintf(message, capacity, XXTRF("%s | %s | %llu bytes"), entry.path, entry.is_directory ? XXTR("directory") : XXTR("file"), (unsigned long long)entry.size);
    }
    xxwidgets_widget_set_text(ui->metadata, message);
    update_details(ui, index);
    free(message);
}

static int apply_advanced(ui_state *ui, int checked)
{
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER && xxwidgets_archivebrowser_set_advanced(ui->members, checked) != XXWIDGETS_OK) {
        xxwidgets_widget_set_value(ui->advanced, ui->advanced_visible);
        show_status(ui, XXTR("Cannot change metadata columns."));
        return 0;
    }
    ui->advanced_visible = checked;
    xxwidgets_widget_set_value(ui->advanced, checked);
    layout(ui, ui->columns, ui->rows);
    update_metadata(ui);
    return 1;
}

/* The library/console reference, with a note on what this window leaves to xfu. */
static char *ui_supported_types_text(size_t *count)
{
    const char *note = XXTR("This window opens, tests and extracts existing archives.\n"
                            "Creating archives and the --reader options below need xfu:\n"
                            "  xfu a <archive> <file>...\n"
                            "  xfu <command> <archive> --reader <name>\n\n");
    char *text = xfu_supported_types_text(count), *joined;
    size_t prefix = strlen(note), length;
    if (!text) return NULL;
    length = strlen(text);
    joined = (char *)malloc(prefix + length + 1);
    if (joined) {
        memcpy(joined, note, prefix);
        memcpy(joined + prefix, text, length + 1);
    }
    free(text);
    return joined;
}

static void show_supported_types(ui_state *ui)
{
    char *text = ui_supported_types_text(NULL);
    if (!text) {
        show_status(ui, XXTR("Not enough memory to show the file types."));
        return;
    }
    if (xxwidgets_text_dialog(ui->window, XXTR("Supported file types"), text) != XXWIDGETS_OK) show_status(ui, XXTR("Cannot show the supported file type dialog."));
    free(text);
}

/* Options: the checkboxes by page; the choices are added after them. */
enum { UI_PAGE_EXTRACTING = 0, UI_PAGE_WINDOW, UI_PAGE_LANGUAGE, UI_PAGE_FORMS, UI_PAGE_FONTS = UI_PAGE_FORMS, UI_PAGE_SHORTCUTS, UI_PAGE_COUNT };
static const struct ui_option {
    int page, desktop; /* desktop: 1 only where the desktop shell does it, 2 in any native window. */
    const char *label, *key;
    int fallback;
} ui_options[] = {{UI_PAGE_EXTRACTING, 0, XXTR_NOOP("Extract into <archive>.unp next to the archive"), UI_SETTING_EXTRACT_BESIDE, 1},
                  {UI_PAGE_EXTRACTING, 0, XXTR_NOOP("Keep the readable part of damaged files"), UI_SETTING_FORCE, 1},
                  {UI_PAGE_EXTRACTING, 0, XXTR_NOOP("Fill in passwords found in the archive"), UI_SETTING_AUTOFILL, 1},
#ifdef __APPLE__
                  {UI_PAGE_EXTRACTING, 1, XXTR_NOOP("Show the extracted files in Finder when done"), UI_SETTING_SHOW_FOLDER, 0},
#endif
                  {UI_PAGE_WINDOW, 0, XXTR_NOOP("Show all details of each file"), UI_SETTING_ADVANCED, 0},
                  {UI_PAGE_WINDOW, 1, XXTR_NOOP("Show the operation log"), UI_SETTING_LOG, 0},
                  {UI_PAGE_WINDOW, 1, XXTR_NOOP("Open the log when something goes wrong"), UI_SETTING_LOG_ON_ERROR, 1},
                  {UI_PAGE_WINDOW, 2, XXTR_NOOP("Keep the window above other windows"), UI_SETTING_ON_TOP, 0},
                  {UI_PAGE_WINDOW, 1, XXTR_NOOP("Remember the window size"), UI_SETTING_KEEP_SIZE, 0},
#ifdef __APPLE__
                  {UI_PAGE_WINDOW, 1, XXTR_NOOP("Remember recently opened archives"), UI_SETTING_RECENT, 1},
#endif
};
#define UI_OPTION_COUNT (sizeof(ui_options) / sizeof(ui_options[0]))
#define UI_LANGUAGE_CAPACITY 64

static int setting_text(const ui_state *ui, const char *key, char *text, size_t capacity)
{
    return xxwidgets_settings_get_text(ui->settings, key, text, capacity);
}

/* An empty text removes the key: the default again. */
static int save_setting_text(ui_state *ui, const char *key, const char *text)
{
    return xxwidgets_settings_set_text(ui->settings, key, text) == XXWIDGETS_OK;
}

/* A choice is stored as its position in a fixed list; 0 is the default. */
static int setting_choice(const ui_state *ui, const char *key, int count)
{
    char text[8];
    if (!setting_text(ui, key, text, sizeof(text)) || text[0] < '0' || text[0] >= '0' + count || text[1]) return 0;
    return text[0] - '0';
}

static int save_setting_choice(ui_state *ui, const char *key, int choice)
{
    char text[2] = "";
    if (choice > 0 && choice < 10) text[0] = (char)('0' + choice);
    text[1] = 0;
    return save_setting_text(ui, key, text);
}

static void load_fonts(ui_state *ui)
{
    xxwidgets_settings_get_fonts(ui->settings, UI_SETTING_FONT, &ui->fonts);
}

static int save_fonts(ui_state *ui)
{
    return xxwidgets_settings_set_fonts(ui->settings, UI_SETTING_FONT, &ui->fonts) == XXWIDGETS_OK;
}

static int fonts_equal(const xxwidgets_font_options *a, const xxwidgets_font_options *b)
{
    size_t i;
    for (i = 0; i < XXWIDGETS_FONT_ROLE_COUNT; ++i) {
        const xxwidgets_font *x = &a->fonts[i], *y = &b->fonts[i];
        if (strcmp(x->family, y->family) || x->point_size != y->point_size || !x->bold != !y->bold || !x->italic != !y->italic) return 0;
    }
    return 1;
}

/* The language of the interface, before any control exists: captions are
 * copied into them. A catalog named by --translation or XFU_TRANSLATION must
 * load; the Language setting's falls back to English with a note. */
static int open_translation(ui_state *ui)
{
    char setting[32], *directory, *path;
    const char *environment = getenv("XFU_TRANSLATION");
    if (ui->smoke && !ui->translation) return xxwidgets_tr_open(ui->app, NULL, NULL, NULL) == XXWIDGETS_OK;
    if (ui->translation || (environment && *environment)) {
        if (xxwidgets_tr_open(ui->app, ui->translation, "XFU_TRANSLATION", &ui->translation_line) == XXWIDGETS_OK) {
            ui->translated = 1;
            return 1;
        }
        ui->translation_failed = 1;
        return 0;
    }
    setting_text(ui, UI_SETTING_LANGUAGE, setting, sizeof(setting));
    directory = xxwidgets_tr_directory("XFileUnpacker", NULL, NULL);
    path = xxwidgets_tr_setting_catalog(directory, UI_CATALOG_PREFIX, setting, NULL);
    if (!path && xxwidgets_tr_language_find(setting)) ui->translation_missing = 1;
    if (xxwidgets_tr_open(ui->app, path, NULL, NULL) != XXWIDGETS_OK) {
        ui->translation_missing = 1;
        (void)xxwidgets_tr_open(ui->app, NULL, NULL, NULL);
    } else ui->translated = path != NULL;
    free(path);
    free(directory);
    return 1;
}

/* System, English, then the languages that have a catalog (and the chosen
 * one, so that OK does not change it). */
static size_t language_choices(const char *current, const char **labels, const char **values, int *selected)
{
    char *directory = xxwidgets_tr_directory("XFileUnpacker", NULL, NULL);
    size_t i, count = 0;
    labels[count] = XXTR("System default");
    values[count++] = XXWIDGETS_TR_SYSTEM;
    labels[count] = "English";
    values[count++] = XXWIDGETS_TR_ENGLISH;
    for (i = 0; i < xxwidgets_tr_language_count() && count < UI_LANGUAGE_CAPACITY; ++i) {
        const xxwidgets_tr_language *language = xxwidgets_tr_language_at(i);
        char *path = xxwidgets_tr_catalog(directory, UI_CATALOG_PREFIX, language->code);
        if (path || !strcmp(language->code, current)) {
            labels[count] = language->name;
            values[count++] = language->code;
        }
        free(path);
    }
    free(directory);
    *selected = 0;
    for (i = 0; i < count; ++i)
        if (!strcmp(values[i], current)) *selected = (int)i;
    return count;
}

/* The size of a cell, from the window, whose size is known in cells and in
 * the system's units. It follows the Controls font. */
static void measure_cells(ui_state *ui)
{
#if defined(_WIN32) || defined(__APPLE__)
    xxwidgets_rect cells;
    int width, height;
    if (ui->backend != XXWIDGETS_BACKEND_NATIVE || xxwidgets_widget_get_rect(ui->window, &cells) != XXWIDGETS_OK || cells.width <= 0 || cells.height <= 0) return;
#ifdef _WIN32
    {
        RECT client;
        if (!GetClientRect((HWND)xxwidgets_widget_native_handle(ui->window), &client)) return;
        width = client.right - client.left;
        height = client.bottom - client.top;
        if (width <= 0 || height <= 0) return;
        ui->cell_width = (width + cells.width / 2) / cells.width;
        ui->cell_height = (height + cells.height / 2) / cells.height;
    }
#else
    if (xxwidgets_window_get_client_size(ui->window, &width, &height) != XXWIDGETS_OK) return;
    ui->cell_width = (double)width / cells.width;
    ui->cell_height = (double)height / cells.height;
#endif
#else
    (void)ui;
#endif
}

static int apply_fonts(ui_state *ui)
{
    if (xxwidgets_app_set_font_options(ui->app, &ui->fonts) != XXWIDGETS_OK) return 0;
    if (!ui->layout_ready) return 1;
    measure_cells(ui);
    ui->window_columns = ui->window_rows = 0; /* Lay out again in the new cells. */
    resize_native(ui);
    return 1;
}

static void apply_window_options(ui_state *ui)
{
    ui->size_units = setting_choice(ui, UI_SETTING_SIZE_UNITS, 3);
    if (ui->backend != XXWIDGETS_BACKEND_NATIVE) return;
    (void)xxwidgets_window_set_topmost(ui->window, xxwidgets_settings_get_bool(ui->settings, UI_SETTING_ON_TOP, 0));
    if (xxwidgets_app_color_scheme_available(ui->app)) {
        static const xxwidgets_color_scheme schemes[] = {XXWIDGETS_COLORS_SYSTEM, XXWIDGETS_COLORS_LIGHT, XXWIDGETS_COLORS_DARK};
        (void)xxwidgets_app_set_color_scheme(ui->app, schemes[setting_choice(ui, UI_SETTING_STYLE, 3)]);
    }
}

#ifdef __APPLE__
static size_t recent_limit(const ui_state *ui)
{
    static const size_t limits[] = {10, 5, 20};
    return limits[setting_choice(ui, UI_SETTING_RECENT_LIMIT, 3)];
}

static int open_recent(ui_state *ui)
{
    xxwidgets_recent_files *recent = NULL;
    size_t i;
    if (ui->recent && xxwidgets_recent_files_limit(ui->recent) == recent_limit(ui)) return 1;
    if (xxwidgets_recent_files_create(recent_limit(ui), &recent) != XXWIDGETS_OK) return 0;
    /* The newest first; add puts each in front. */
    for (i = ui->recent ? xxwidgets_recent_files_count(ui->recent) : 0; i-- > 0;) (void)xxwidgets_recent_files_add(recent, xxwidgets_recent_files_get(ui->recent, i));
    if (!ui->recent && ui->recent_path) (void)xxwidgets_recent_files_load(recent, ui->recent_path);
    xfu_native_shell_set_recent(ui->shell, recent);
    xxwidgets_recent_files_destroy(ui->recent);
    ui->recent = recent;
    return 1;
}
#endif

#ifdef XFU_DESKTOP_SHELL
static int install_native_shortcuts(ui_state *ui);
#endif
static xxwidgets_options_form_field *add_field(xxwidgets_form_page_values *page, xxwidgets_form_field_kind kind, const char *label)
{
    xxwidgets_options_form_field *field = &page->fields[page->count++];
    field->kind = kind;
    field->label = label;
    return field;
}

static xxwidgets_options_form_field *add_choice(xxwidgets_form_page_values *page, const char *label, const char *const *items, size_t count, int value)
{
    xxwidgets_options_form_field *field = add_field(page, XXWIDGETS_FORM_COMBOBOX, label);
    field->items = items;
    field->item_count = count;
    field->value = value;
    return field;
}

/* The entry in the context menu of files. The system keeps it: there is no
 * setting. */
static xxwidgets_context_config context_entry(const char *program, char *caption, size_t size)
{
    snprintf(caption, size, XXTR("Open with %s"), "XFileUnpacker");
    return (xxwidgets_context_config){"XFileUnpacker", caption, "*", program, XXWIDGETS_CONTEXT_CURRENT_USER};
}

/* A list of pages. The terminal edition has no fonts of its own, and shows
 * only the options it follows. */
static xxwidgets_status options_dialog(ui_state *ui, int *accepted)
{
    static const char *const titles[UI_PAGE_FORMS] = {XXTR_NOOP("Extracting"), XXTR_NOOP("Window"), XXTR_NOOP("Language")};
    const char *languages[UI_LANGUAGE_CAPACITY], *codes[UI_LANGUAGE_CAPACITY];
    const char *units[3], *styles[3];
#ifdef __APPLE__
    static const char *const limits[] = {"10", "5", "20"};
    xxwidgets_options_form_field *limit = NULL;
#endif
    xxwidgets_options_form_field fields[UI_PAGE_FORMS][UI_OPTION_COUNT + 6], *in_menu = NULL, *boxes[UI_OPTION_COUNT] = {0}, *size_units, *language, *style = NULL;
#ifdef XFU_DESKTOP_SHELL
    xxwidgets_shortcut_edit keys[UI_SHORTCUT_COUNT];
    xxwidgets_shortcuts_page_values shortcuts = {keys, UI_SHORTCUT_COUNT};
#endif
    xxwidgets_form_page_values values[UI_PAGE_FORMS];
    xxwidgets_options_page pages[UI_PAGE_COUNT];
    xxwidgets_font_options fonts = ui->fonts;
    char current[32];
    size_t i, page, count = UI_PAGE_FORMS;
    int selected = 0, desktop = desktop_shell(ui), okay = 1, registered = 0;
    char *program = NULL, menu_caption[128];
    xxwidgets_context_config entry;
    xxwidgets_status status;
    memset(fields, 0, sizeof(fields));
    for (page = 0; page < UI_PAGE_FORMS; ++page) {
        values[page].fields = fields[page];
        values[page].count = 0;
    }
    for (i = 0; i < UI_OPTION_COUNT; ++i) {
        if (ui_options[i].desktop == 2 ? ui->backend != XXWIDGETS_BACKEND_NATIVE : ui_options[i].desktop && !desktop) continue;
        boxes[i] = add_field(&values[ui_options[i].page], XXWIDGETS_FORM_CHECKBOX, XXTR(ui_options[i].label));
        boxes[i]->default_value = ui_options[i].fallback;
        boxes[i]->value = xxwidgets_settings_get_bool(ui->settings, ui_options[i].key, ui_options[i].fallback);
    }
#ifdef __APPLE__
    if (desktop) limit = add_choice(&values[UI_PAGE_WINDOW], XXTR("Recent archives to remember:"), limits, 3, setting_choice(ui, UI_SETTING_RECENT_LIMIT, 3));
#endif
    units[0] = XXTR("As the system does");
    units[1] = XXTR("1 KB = 1000 bytes");
    units[2] = XXTR("1 KB = 1024 bytes");
    size_units = add_choice(&values[UI_PAGE_WINDOW], XXTR("File sizes:"), units, 3, setting_choice(ui, UI_SETTING_SIZE_UNITS, 3));
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE && xxwidgets_app_color_scheme_available(ui->app)) {
        styles[0] = XXTR("As the system does");
        styles[1] = XXTR("Light");
        styles[2] = XXTR("Dark");
        style = add_choice(&values[UI_PAGE_WINDOW], XXTR("Colors:"), styles, 3, setting_choice(ui, UI_SETTING_STYLE, 3));
    }
    /* Only where the system has such a menu. The macOS smoke test has a home
     * folder of its own; the others leave the user's menus alone. */
#ifdef __APPLE__
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE && xxwidgets_context_available()) program = xxwidgets_context_program();
#else
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE && !ui->smoke && xxwidgets_context_available()) program = xxwidgets_context_program();
#endif
    if (program) {
        entry = context_entry(program, menu_caption, sizeof(menu_caption));
        if (xxwidgets_context_is_registered(&entry, &registered) == XXWIDGETS_OK) {
            in_menu = add_field(&values[UI_PAGE_WINDOW], XXWIDGETS_FORM_CHECKBOX, XXTR("Add to context menu"));
            in_menu->value = registered;
            add_field(&values[UI_PAGE_WINDOW], XXWIDGETS_FORM_LABEL, xxwidgets_context_hint(ui->app));
        }
    }
    setting_text(ui, UI_SETTING_LANGUAGE, current, sizeof(current));
    i = language_choices(current, languages, codes, &selected);
    language = add_choice(&values[UI_PAGE_LANGUAGE], XXTR("Interface language:"), languages, i, selected);
    add_field(&values[UI_PAGE_LANGUAGE], XXWIDGETS_FORM_LABEL, XXTR("Another language is used the next time the program starts."));
    for (page = 0; page < UI_PAGE_FORMS; ++page) {
        status = xxwidgets_options_page_form(&pages[page], XXTR(titles[page]), &values[page]);
        if (status != XXWIDGETS_OK) goto done;
    }
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) {
        status = xxwidgets_options_page_fonts(&pages[UI_PAGE_FONTS], XXTR("Fonts"), &fonts);
        if (status != XXWIDGETS_OK) goto done;
        pages[UI_PAGE_FONTS].height = 23;
        count = UI_PAGE_FONTS + 1;
#ifdef XFU_DESKTOP_SHELL
        if (desktop) {
            xxwidgets_shortcut_set_get_edits(&ui->shortcuts, keys);
            status = xxwidgets_options_page_shortcuts(&pages[UI_PAGE_SHORTCUTS], XXTR("Shortcuts"), &shortcuts);
            if (status != XXWIDGETS_OK) goto done;
            count = UI_PAGE_COUNT;
        }
#endif
    }
    if (ui->options_page >= count) ui->options_page = 0;
    status = xxwidgets_options_pages_dialog(ui->window, XXTR("XFileUnpacker - Options"), pages, count, &ui->options_page, accepted);
    if (status == XXWIDGETS_OK && *accepted && in_menu && in_menu->value != registered && xxwidgets_context_set_enabled(&entry, in_menu->value) != XXWIDGETS_OK) okay = 0;
done:
    free(program);
    if (status != XXWIDGETS_OK || !*accepted) return status;
    for (i = 0; i < UI_OPTION_COUNT; ++i)
        if (boxes[i] && xxwidgets_settings_set_bool(ui->settings, ui_options[i].key, boxes[i]->value != 0) != XXWIDGETS_OK) okay = 0;
    if (!save_setting_choice(ui, UI_SETTING_SIZE_UNITS, size_units->value)) okay = 0;
    if (style && !save_setting_choice(ui, UI_SETTING_STYLE, style->value)) okay = 0;
#ifdef XFU_DESKTOP_SHELL
    if (count == UI_PAGE_COUNT && xxwidgets_shortcut_set_set_edits(&ui->shortcuts, keys)) {
        if (!install_native_shortcuts(ui)) okay = 0;
        if (xxwidgets_shortcut_set_save(&ui->shortcuts, ui->settings, UI_SETTING_SHORTCUTS) != XXWIDGETS_OK) okay = 0;
    }
#endif
#ifdef __APPLE__
    if (limit && (!save_setting_choice(ui, UI_SETTING_RECENT_LIMIT, limit->value) || !open_recent(ui))) okay = 0;
#endif
    if (language->value != selected) {
        if (!save_setting_text(ui, UI_SETTING_LANGUAGE, language->value > 0 ? codes[language->value] : "")) okay = 0;
        else show_status(ui, XXTR("The new language is used the next time the program starts."));
    }
    if (count > UI_PAGE_FONTS && !fonts_equal(&fonts, &ui->fonts)) {
        xxwidgets_font_options previous = ui->fonts;
        ui->fonts = fonts;
        if (!apply_fonts(ui)) {
            ui->fonts = previous;
            okay = 0;
        } else if (!save_fonts(ui)) okay = 0;
    }
    return okay ? XXWIDGETS_OK : XXWIDGETS_PLATFORM_ERROR;
}

static void show_options(ui_state *ui)
{
    int accepted = 0;
    if (ui->job || ui->closing) return;
    if (options_dialog(ui, &accepted) != XXWIDGETS_OK) show_status(ui, XXTR("Cannot open or save Options."));
    if (!accepted) return;
    apply_window_options(ui);
    ui->force_enabled = xxwidgets_settings_get_bool(ui->settings, UI_SETTING_FORCE, 1);
    xxwidgets_widget_set_value(ui->force, ui->force_enabled);
    if (apply_advanced(ui, xxwidgets_settings_get_bool(ui->settings, UI_SETTING_ADVANCED, 0))) {
        ui->log_visible = xxwidgets_settings_get_bool(ui->settings, UI_SETTING_LOG, 0);
        layout(ui, ui->columns, ui->rows);
    }
}

static void change_advanced(ui_state *ui, int checked)
{
    int previous = ui->advanced_visible;
    if (!apply_advanced(ui, checked)) return;
    if (xxwidgets_settings_set_bool(ui->settings, UI_SETTING_ADVANCED, checked) != XXWIDGETS_OK) {
        apply_advanced(ui, previous);
        show_status(ui, XXTR("Cannot save the Advanced setting."));
    }
}

/* Force only changes the next Extract (xfu_request.force / --force salvage); it
 * needs no relayout, just the remembered flag and the saved setting. */
static void change_force(ui_state *ui, int checked)
{
    ui->force_enabled = checked;
    xxwidgets_widget_set_value(ui->force, checked);
    if (xxwidgets_settings_set_bool(ui->settings, UI_SETTING_FORCE, checked) != XXWIDGETS_OK) show_status(ui, XXTR("Cannot save the Force setting."));
}

/* Handle names are case-insensitive; punctuation separates words only.
 * Thus TAR_GZ and tar.gz name the same unpack operation. Numeric IDs must
 * belong to the unpack-handle catalog, never the file-inspection enum. */
static int handle_name_equal(const char *left, const char *right)
{
    for (;;) {
        unsigned char a, b;
        while (*left && !((*left >= '0' && *left <= '9') || (*left >= 'A' && *left <= 'Z') || (*left >= 'a' && *left <= 'z'))) ++left;
        while (*right && !((*right >= '0' && *right <= '9') || (*right >= 'A' && *right <= 'Z') || (*right >= 'a' && *right <= 'z'))) ++right;
        a = (unsigned char)*left;
        b = (unsigned char)*right;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 'a' - 'A');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 'a' - 'A');
        if (a != b) return 0;
        if (!a) return 1;
        ++left;
        ++right;
    }
}

static int parse_unpack_handle(const char *name, xx_unpack_handle_t *handle)
{
    xx_list_t *supported;
    size_t i;
    unsigned long numeric = 0;
    int is_numeric = 0, found = 0;
    char *end;
    if (!name || !*name) return 0;
    if (strlen(name) >= 13) {
        char prefix[14];
        memcpy(prefix, name, 13);
        prefix[13] = 0;
        if (handle_name_equal(prefix, "XX_FILE_TYPE_")) name += 13;
    }
    if (handle_name_equal(name, "auto") || handle_name_equal(name, "automatic")) {
        handle->type = XX_FILE_TYPE_UNKNOWN;
        handle->carrier = XX_UNPACK_CARRIER_NONE;
        return 1;
    }
    if (handle_name_equal(name, "gzip")) name = "gz";
    else if (handle_name_equal(name, "bzip2")) name = "bz2";
    else if (handle_name_equal(name, "tar.zst")) name = "tar.zstd";
    if (*name >= '0' && *name <= '9') {
        errno = 0;
        numeric = strtoul(name, &end, 10);
        /* 7ZIP is a name, not a malformed numeric ID. */
        if (!*end) {
            if (errno || numeric > UINT32_MAX) return 0;
            if (!numeric) {
                handle->type = XX_FILE_TYPE_UNKNOWN;
                handle->carrier = XX_UNPACK_CARRIER_NONE;
                return 1;
            }
            is_numeric = 1;
        }
    }
    supported = xx_format_get_supported_unpack_handle_types();
    if (!supported) return 0;
    for (i = 0; i < xx_list_count(supported); ++i) {
        xx_unpack_handle_t candidate = *(const xx_unpack_handle_t *)xx_list_at(supported, i);
        if ((is_numeric && candidate.carrier == XX_UNPACK_CARRIER_NONE && numeric == (unsigned long)candidate.type) ||
            (!is_numeric && handle_name_equal(name, xx_format_unpack_handle_to_string(candidate)))) {
            *handle = candidate;
            found = 1;
            break;
        }
    }
    xx_list_destroy(supported);
    return found;
}

static const char *unpack_handle_label(xx_unpack_handle_t type)
{
    return type.type == XX_FILE_TYPE_UNKNOWN ? XXTR("Automatic") : xx_format_unpack_handle_to_string(type);
}

static int populate_file_types(ui_state *ui, const ui_job *job)
{
    xx_meta_string *records = NULL;
    xx_str_w_s *labels = NULL;
    xx_unpack_handle_t *offered = NULL;
    char *path = NULL;
    size_t i, selected = 0, displayed = job->type_count ? job->type_count : 1;
    int result = 0, found = 0;
    if (displayed > INT_MAX || displayed > SIZE_MAX / sizeof(*records) || displayed > SIZE_MAX / sizeof(*labels) || job->type_count > SIZE_MAX / sizeof(*offered))
        return 0;
    records = (xx_meta_string *)calloc(displayed, sizeof(*records));
    labels = (xx_str_w_s *)calloc(displayed, sizeof(*labels));
    path = copy_text(job->archive_path);
    if (job->type_count) offered = (xx_unpack_handle_t *)malloc(job->type_count * sizeof(*offered));
    if (!records || !labels || !path || (job->type_count && !offered)) goto done;
    if (job->type_count) {
        memcpy(offered, job->file_types, job->type_count * sizeof(*offered));
        selected = job->type_count - 1;
    }
    for (i = 0; i < displayed; ++i) {
        xx_unpack_handle_t type = job->type_count ? job->file_types[i] : (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        const char *label = !job->type_count && job->archive_path[0] ? XXTR("No unpacker") : unpack_handle_label(type);
        labels[i].data = xx_str_utf8_to_unicode(label);
        if (!labels[i].data) goto done;
        labels[i].length = wcslen(labels[i].data);
        labels[i].capacity = labels[i].length + 1;
        labels[i].is_view = true;
        records[i].meta_string = labels + i;
        records[i].var.type = XX_VAR_TYPE_UINT32;
        records[i].var.val.u32 = (uint32_t)type.type;
        if (handle_equal(type, job->selected_type)) {
            selected = i;
            found = 1;
        }
    }
    if (xxwidgets_combobox_set_records(ui->file_type, records, displayed) != XXWIDGETS_OK || xxwidgets_widget_set_value(ui->file_type, (int)selected) != XXWIDGETS_OK)
        goto done;
    free(ui->file_types_path);
    ui->file_types_path = path;
    path = NULL;
    ui->selected_type = job->type_count ? job->file_types[selected] : (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
    ui->file_type_count = job->type_count;
    free(ui->offered_types);
    ui->offered_types = offered;
    offered = NULL;
    ui->selected_not_archive = 0;
    if (!job->type_count || !found) ui->type_chosen = 0;
    xxwidgets_widget_set_enabled(ui->file_type, !ui->busy && ui->file_type_count != 0);
    result = 1;
done:
    if (labels)
        for (i = 0; i < displayed; ++i) xx_str_wfree(labels[i].data);
    free(records);
    free(labels);
    free(offered);
    free(path);
    return result;
}

/* Whether the archive browser can show a member path. It refuses a '..'
 * component and a file without a name, and with one such path the whole
 * listing; extraction refuses those members anyway. */
static int browsable_path(const char *path, int is_directory)
{
    const char *cursor = path;
    int named = 0;
    if (!path || !path[0]) return 0;
    while (*cursor) {
        const char *start;
        size_t length;
        while (*cursor == '/' || *cursor == '\\') ++cursor;
        start = cursor;
        while (*cursor && *cursor != '/' && *cursor != '\\') ++cursor;
        length = (size_t)(cursor - start);
        if (length == 2 && start[0] == '.' && start[1] == '.') return 0;
        if (length && (length != 1 || start[0] != '.')) named = 1;
    }
    return named || is_directory;
}

static int populate_members(ui_state *ui, ui_job *job)
{
    xxwidgets_archive_entry *entries = NULL;
    xxwidgets_status status;
    size_t i;
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        xxwidgets_archive_browser_entry *members = NULL;
        size_t *sources = NULL, shown = 0, hidden = 0;
        char *note = NULL;
        if (job->entry_count) {
            members = (xxwidgets_archive_browser_entry *)calloc(job->entry_count, sizeof(*members));
            sources = (size_t *)malloc(job->entry_count * sizeof(*sources));
            if (!members || !sources) {
                free(members);
                free(sources);
                return 0;
            }
        }
        for (i = 0; i < job->entry_count; ++i) {
            xxwidgets_archive_browser_entry *member = &members[shown];
            if (!browsable_path(job->entries[i].name, job->entries[i].is_directory)) {
                /* One note names the first, escaped as the log is; the
                 * members stay listed. */
                if (!hidden++) {
                    const char *name = job->unsafe_name ? job->unsafe_name : job->entries[i].name;
                    const char *format = XXTRF("Unsafe member path, not shown in the folder view: %s");
                    size_t length = strlen(format) + strlen(name) + 1;
                    note = (char *)malloc(length);
                    if (note) snprintf(note, length, format, name);
                }
                continue;
            }
            sources[shown++] = i;
            member->path = job->entries[i].name;
            member->is_directory = job->entries[i].is_directory;
            if (job->entries[i].unpacked_size >= 0) {
                member->size = (uint64_t)job->entries[i].unpacked_size;
                member->flags |= XXWIDGETS_ARCHIVE_SIZE_KNOWN;
            }
            if (job->entries[i].packed_size >= 0) {
                member->packed_size = (uint64_t)job->entries[i].packed_size;
                member->flags |= XXWIDGETS_ARCHIVE_PACKED_SIZE_KNOWN;
            }
            member->modified = job->entries[i].modified;
            member->attributes = job->entries[i].attributes;
            if (job->entries[i].is_encrypted) {
                const char *original = job->entries[i].attributes, *word = XXTR("Encrypted");
                size_t length = strlen(word) + strlen(original) + 3;
                char *marked = (char *)malloc(length);
                member->attributes = marked;
                if (!marked) {
                    size_t j;
                    for (j = 0; j < shown; ++j) {
                        free((void *)members[j].properties);
                        if (job->entries[sources[j]].is_encrypted) free((void *)members[j].attributes);
                    }
                    free(members);
                    free(sources);
                    free(note);
                    return 0;
                }
                snprintf(marked, length, "%s%s%s", word, original[0] ? "; " : "", original);
            }
            if (job->entries[i].property_count) {
                size_t j;
                xxwidgets_archive_property *properties = (xxwidgets_archive_property *)calloc(job->entries[i].property_count, sizeof(*properties));
                if (!properties) {
                    for (j = 0; j < shown; ++j) {
                        free((void *)members[j].properties);
                        if (job->entries[sources[j]].is_encrypted) free((void *)members[j].attributes);
                    }
                    free(members);
                    free(sources);
                    free(note);
                    return 0;
                }
                member->properties = properties;
                member->property_count = job->entries[i].property_count;
                for (j = 0; j < member->property_count; ++j) {
                    properties[j].name = job->entries[i].properties[j].name;
                    properties[j].value = job->entries[i].properties[j].value;
                }
            }
        }
        status = xxwidgets_archivebrowser_set_entries(ui->members, members, shown);
        for (i = 0; i < shown; ++i) {
            free((void *)members[i].properties);
            if (job->entries[sources[i]].is_encrypted) free((void *)members[i].attributes);
        }
        free(members);
        if (status != XXWIDGETS_OK) {
            free(sources);
            free(note);
            return 0;
        }
        free(ui->browser_sources);
        ui->browser_sources = hidden ? sources : NULL;
        ui->browser_count = shown;
        if (!hidden) free(sources);
        if (hidden) {
            char more[128];
            if (hidden > 1) {
                snprintf(more, sizeof(more), XXTRF(" (and %zu more)"), hidden - 1);
                if (note) {
                    char *grown = (char *)realloc(note, strlen(note) + strlen(more) + 1);
                    if (grown) {
                        note = grown;
                        strcat(note, more);
                    }
                }
            }
            append_log(ui, note ? note : XXTR("Unsafe member paths are not shown in the folder view."));
            free(note);
        }
        {
            /* The path bar and title show the archive's path escaped as the
             * log does: a format control in it must not show it reversed. */
            char *shown = display_text(job->archive_path);
            xxwidgets_archivebrowser_set_archive(ui->members, shown ? shown : "");
            if (desktop_shell(ui) && shown) {
                size_t length = strlen(shown) + 24;
                char *title = (char *)malloc(length);
                if (title) {
                    snprintf(title, length, "%s - XFileUnpacker", shown);
                    xxwidgets_widget_set_text(ui->window, title);
                    free(title);
                }
            }
            free(shown);
        }
        free_entries(ui->listed_entries, ui->listed_count);
        ui->listed_entries = job->entries;
        ui->listed_count = job->entry_count;
        job->entries = NULL;
        job->entry_count = job->entry_capacity = 0;
        free(ui->members_archive);
        ui->members_archive = copy_text(job->archive_path);
        ui->members_type = job->have_file_types ? job->selected_type : job->request.handle;
        if (!autofill_listing_password(ui, job)) return 0;
        update_metadata(ui);
        return 1;
    }
    if (job->entry_count) {
        entries = (xxwidgets_archive_entry *)calloc(job->entry_count, sizeof(*entries));
        if (!entries) return 0;
    }
    for (i = 0; i < job->entry_count; ++i) {
        entries[i].path = job->entries[i].name;
        entries[i].size = job->entries[i].unpacked_size >= 0 ? (uint64_t)job->entries[i].unpacked_size : 0;
        entries[i].is_directory = job->entries[i].is_directory;
    }
    status = xxwidgets_archiveview_set_entries(ui->members, entries, job->entry_count);
    free(entries);
    if (status != XXWIDGETS_OK) return 0;
    free_entries(ui->listed_entries, ui->listed_count);
    ui->listed_entries = job->entries;
    ui->listed_count = job->entry_count;
    job->entries = NULL;
    job->entry_count = job->entry_capacity = 0;
    free(ui->members_archive);
    ui->members_archive = copy_text(job->archive_path);
    ui->members_type = job->have_file_types ? job->selected_type : job->request.handle;
    if (!autofill_listing_password(ui, job)) return 0;
    update_metadata(ui);
    return 1;
}

static int clear_members(ui_state *ui)
{
    xxwidgets_status status;
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        status = xxwidgets_archivebrowser_set_entries(ui->members, NULL, 0);
        /* The path bar must not keep naming the archive that was listed. */
        if (status == XXWIDGETS_OK) status = xxwidgets_archivebrowser_set_archive(ui->members, "");
    } else status = xxwidgets_archiveview_set_entries(ui->members, NULL, 0);
    if (status != XXWIDGETS_OK) return 0;
    free(ui->browser_sources);
    ui->browser_sources = NULL;
    ui->browser_count = 0;
    free(ui->members_archive);
    ui->members_archive = NULL;
    ui->members_type = (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
    free_entries(ui->listed_entries, ui->listed_count);
    ui->listed_entries = NULL;
    ui->listed_count = 0;
    update_metadata(ui);
    return 1;
}

#ifndef _WIN32
/* Fields are not run through a shell: "~" and "~/..." mean the home folder,
 * not a directory literally named "~". The field then shows the full path. */
static void expand_home_field(xxwidgets_widget *field)
{
    char *text = widget_text(field), *expanded;
    const char *home = getenv("HOME");
    if (text && text[0] == '~' && (!text[1] || text[1] == '/') && home && home[0]) {
        size_t home_length = strlen(home), rest = strlen(text + 1);
        expanded = (char *)malloc(home_length + rest + 1);
        if (expanded) {
            memcpy(expanded, home, home_length);
            memcpy(expanded + home_length, text + 1, rest + 1);
            xxwidgets_widget_set_text(field, expanded);
            free(expanded);
        }
    }
    free(text);
}
#endif

static int start_job(ui_state *ui, xfu_command command)
{
    ui_job *job;
    char message[256];
    int known_file, requested_type;
    int retrieve = command == XFU_COMMAND_LIST && ui->pending_password_retrieval;
    if (ui->job) return 0;
#ifndef _WIN32
    expand_home_field(ui->archive_path);
    expand_home_field(ui->output_dir);
#endif
    ui->pending_password_retrieval = 0;
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job) {
        show_status(ui, XXTR("Out of memory."));
        return 0;
    }
    if (!mutex_init(&job->mutex)) {
        free(job);
        show_status(ui, XXTR("Cannot initialize worker."));
        return 0;
    }
    job->archive_path = widget_text(ui->archive_path);
    job->output_dir = widget_text(ui->output_dir);
    if (!job->archive_path || !job->output_dir) {
        show_status(ui, XXTR("Out of memory."));
        job_destroy(job);
        return 0;
    }
    if (!job->archive_path[0]) {
        show_status(ui, XXTR("Open an archive first."));
        job_destroy(job);
        return 0;
    }
    job->retrieve_password = retrieve;
    job->retrieve_member = SIZE_MAX;
    if (retrieve && ui->password_listed_archive && !strcmp(ui->password_listed_archive, job->archive_path)) {
        size_t source = SIZE_MAX;
        if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
            xxwidgets_archive_browser_entry entry;
            xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry);
            source = browser_listed(ui, source);
        } else {
            xxwidgets_archive_entry entry;
            xxwidgets_archiveview_get_selection(ui->members, &source, &entry);
        }
        if (source < ui->listed_count) {
            job->retrieve_member = source;
            job->retrieve_member_name = copy_text(ui->listed_entries[source].name);
            if (!job->retrieve_member_name) {
                job_destroy(job);
                return 0;
            }
        }
    }
    if (!password_archive_changed(ui, job->archive_path) || (!retrieve && ui->password_manual && !password_snapshot(ui, &job->password))) {
        show_status(ui, XXTR("Cannot read the archive password."));
        job_destroy(job);
        return 0;
    }
    job->request.command = command;
    job->retrieve_revision = ui->password_archive_revision;
    job->request.archive_path = job->archive_path;
    job->request.output_dir = job->output_dir[0] ? job->output_dir : ".";
    /* Automatic values describe a selected member's recovered credential.
     * They must not override other groups in a reader that recovers each
     * member separately. Only an explicit startup value or user edit is an
     * operation-wide override, including an explicitly empty password. */
    job->request.password = job->password;
    if (ui->password_smoke == 2 &&
        (((ui->password_smoke_expected != NULL) != (ui->password_manual != 0)) || ((job->request.password == NULL) != (ui->password_smoke_expected == NULL)) ||
         (job->request.password && strcmp(job->request.password, ui->password_smoke_expected)))) {
        show_status(ui, "Password smoke: manual job value changed.");
        job_destroy(job);
        return 0;
    }
    if (retrieve && job->request.password) {
        job_destroy(job);
        return 0;
    }
    if (ui->password_smoke == 1 && (ui->password_manual || job->password || job->request.password)) {
        show_status(ui, "Password smoke: automatic value became a caller override.");
        job_destroy(job);
        return 0;
    }
    if (ui->password_smoke == 3 && command == XFU_COMMAND_TEST && (ui->password_manual || job->password || job->request.password)) {
        show_status(ui, "Password retrieval smoke: recovered value became a caller override.");
        job_destroy(job);
        return 0;
    }
    job->request.callbacks.user = job;
    job->request.callbacks.log = job_log;
    job->request.callbacks.entry = job_entry;
    job->request.callbacks.progress = job_progress;
    job->request.callbacks.cancelled = job_cancelled;
    job->request.callbacks.unpack_handle_types = job_unpack_handle_types;
    job->request.callbacks.walk_end = job_walk_end;
    job->request.callbacks.not_archive = job_not_archive;
    job->request.callbacks.encryption = job_encryption;
    job->worker_progress = xx_pd_init();
    job->overall_level = -1;
    job->status_percent = -1;
    job->request.progress_state = &job->worker_progress;
    job->smoke_progress_delay = ui->progress_smoke;
    known_file = ui->file_types_path && !strcmp(ui->file_types_path, job->archive_path);
    requested_type = ui->pending_type_path && !strcmp(ui->pending_type_path, job->archive_path);
    free(ui->pending_type_path);
    ui->pending_type_path = NULL;
    /* Only a type the user picked is forced on the file. A detected one is
     * detected again: the file at that path may have changed since (a
     * finished download, another archive or a non-archive put there). */
    if (requested_type || (known_file && ui->type_chosen)) job->request.handle = ui->selected_type;
    else if (!known_file) {
        ui->selected_type = (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        ui->type_chosen = 0;
    }
    if (ui->selected_type.type == XX_FILE_TYPE_UNKNOWN) {
        ui_job initial = {0};
        initial.archive_path = "";
        initial.selected_type = (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        if (!populate_file_types(ui, &initial)) {
            show_status(ui, XXTR("Cannot reset the file type list."));
            job_destroy(job);
            return 0;
        }
        if (!clear_members(ui)) {
            show_status(ui, XXTR("Cannot clear the archive listing."));
            job_destroy(job);
            return 0;
        }
    }
    /* Salvage damaged member streams on Extract when the Force box is ticked. */
    job->request.force = command == XFU_COMMAND_EXTRACT && ui->force_enabled != 0;
    if (command == XFU_COMMAND_EXTRACT && ui->pending_extract_selected) {
        size_t count = 0, i;
        ui->pending_extract_selected = 0;
        if (xxwidgets_archivebrowser_selected_sources(ui->members, NULL, 0, &count) != XXWIDGETS_OK || !count || count > SIZE_MAX / sizeof(*job->selected_records)) {
            show_status(ui, XXTR("Select the files to extract first."));
            job_destroy(job);
            return 0;
        }
        job->selected_records = (size_t *)malloc(count * sizeof(*job->selected_records));
        if (!job->selected_records || xxwidgets_archivebrowser_selected_sources(ui->members, job->selected_records, count, &count) != XXWIDGETS_OK) {
            show_status(ui, XXTR("Cannot collect the selected members."));
            job_destroy(job);
            return 0;
        }
        /* Ascending browser sources map to ascending listed records. */
        for (i = 0; i < count; ++i) job->selected_records[i] = browser_listed(ui, job->selected_records[i]);
        job->request.extract_selected = true;
        job->request.selected_records = job->selected_records;
        job->request.selected_record_count = count;
        job->request.callbacks.entry = NULL;
    }
#ifdef _WIN32
    job->thread = CreateThread(NULL, 0, job_worker, job, 0, NULL);
    if (!job->thread) {
#else
    if (pthread_create(&job->thread, NULL, job_worker, job) != 0) {
#endif
        show_status(ui, XXTR("Cannot start archive worker."));
        job_destroy(job);
        return 0;
    }
    job->thread_started = 1;
    ui->job = job;
    set_busy(ui, 1);
    xxwidgets_widget_set_value(ui->progress, 0);
    show_status(ui, command_started(command));
    if (command == XFU_COMMAND_EXTRACT) {
        xx_pd_struct snapshot = xx_pd_init();
        xxwidgets_status status;
        ui->progress_smoke_started = progress_clock();
        status = xxwidgets_process_dialog(ui->window, XXTR("Extracting archive"), &snapshot, job_dialog_update, ui);
        /* A UI failure still delivers stop, and this controller owns joining.
         * Keep the job and its mutex alive until the worker has exited. */
        if (status != XXWIDGETS_OK) cancel_job(ui);
        job_join(job);
        /* Cancelled from the dialog: as after the main Cancel, a second Enter
         * must not land on Extract and start it again. */
        if (job->cancel_requested && !ui->closing) ui->busy_focus = ui->members;
        if (status != XXWIDGETS_OK) {
            snprintf(message, sizeof(message), XXTRF("Progress dialog: %s"), xxwidgets_status_string(status));
            if (ui->progress_smoke) fprintf(stderr, "%s\n", message);
            append_log(ui, message);
            job->result = 2;
        }
        if (ui->progress_smoke && ((ui->progress_smoke == 1 && ui->progress_smoke_shown) || (ui->progress_smoke > 1 && ui->progress_smoke_shown != 1) ||
                                   (ui->progress_smoke == 3 && (!ui->progress_smoke_cancelled || !snapshot.is_stop || job->result != 1)))) {
            fprintf(stderr, "Threaded progress smoke: mode=%d shown=%d cancel=%d stopped=%d result=%d\n", ui->progress_smoke, ui->progress_smoke_shown,
                    ui->progress_smoke_cancelled, snapshot.is_stop != 0, job->result);
            append_log(ui, "Threaded progress smoke check failed.");
            job->result = 2;
        }
    }
    return 1;
}

static void cancel_job(ui_state *ui)
{
    if (!ui->job) return;
    mutex_lock(&ui->job->mutex);
    ui->job->cancel_requested = 1;
    mutex_unlock(&ui->job->mutex);
    show_status(ui, XXTR("Stopping archive worker..."));
    ui->busy_focus = ui->members;
}

/* A member path without its trailing separators, so a folder record ("b/",
 * or "b" in 7z) and a folder implied by its members ("b/") match. */
static int same_member_path(const char *a, const char *b)
{
    size_t m = strlen(a), n = strlen(b);
    while (m && (a[m - 1] == '/' || a[m - 1] == '\\')) --m;
    while (n && (b[n - 1] == '/' || b[n - 1] == '\\')) --n;
    return m == n && !strncmp(a, b, m);
}

static size_t member_rows(ui_state *ui)
{
    return xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER ? xxwidgets_archivebrowser_visible_count(ui->members)
                                                                          : xxwidgets_archiveview_count(ui->members);
}

/* The path of a members row (a browser row in the folder shown, or an
 * archive view entry), borrowed from the widget, and whether it is a folder;
 * NULL on failure. */
static const char *member_row_path(ui_state *ui, size_t row, int *is_directory)
{
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        xxwidgets_archive_browser_entry entry;
        size_t source;
        if (xxwidgets_archivebrowser_get_entry(ui->members, row, &source, &entry) != XXWIDGETS_OK) return NULL;
        *is_directory = entry.is_directory != 0;
        return entry.path;
    } else {
        xxwidgets_archive_entry entry;
        if (xxwidgets_archiveview_get_entry(ui->members, row, &entry) != XXWIDGETS_OK) return NULL;
        *is_directory = entry.is_directory != 0;
        return entry.path;
    }
}

/* The current members row, so a relisting can show it again: its path,
 * whether it is a folder (a file "b" and a folder "b/" are different rows)
 * and which of the rows with that path and kind it is (archives can hold a
 * path twice). NULL when nothing is current. */
static char *current_member_path(ui_state *ui, size_t *occurrence, int *is_directory)
{
    const char *path;
    size_t row;
    int value = -1, kind = 0;
    *occurrence = 0;
    *is_directory = 0;
    if (xxwidgets_widget_get_value(ui->members, &value) != XXWIDGETS_OK || value < 0 || !(path = member_row_path(ui, (size_t)value, is_directory))) return NULL;
    for (row = 0; row < (size_t)value; ++row) {
        const char *other = member_row_path(ui, row, &kind);
        if (other && kind == *is_directory && same_member_path(other, path)) ++*occurrence;
    }
    return copy_text(path);
}

/* Make that row current again if the listing still has it. */
static int select_member_path(ui_state *ui, const char *path, size_t occurrence, int is_directory)
{
    size_t row, count, seen = 0;
    int found = -1, kind = 0;
    if (!path) return 0;
    count = member_rows(ui);
    for (row = 0; row < count && row <= INT_MAX; ++row) {
        const char *other = member_row_path(ui, row, &kind);
        if (!other || kind != is_directory || !same_member_path(other, path)) continue;
        found = (int)row; /* Fewer copies than before: the last one. */
        if (seen++ == occurrence) break;
    }
    return found >= 0 && xxwidgets_widget_set_value(ui->members, found) == XXWIDGETS_OK;
}

/* Whether a Test or Extract of the archive on screen leaves the listing (and
 * the user's folder and selection) alone. It does while the members the run
 * read match the listing. A run that read every member (with or without
 * failed members) must match it all; one that was cancelled or stopped early
 * may have read only the first of them. A file replaced on disk shows as a
 * mismatch, or as a detected type chain without the type it was listed as. */
static int keep_listing(const ui_state *ui, const ui_job *job, int cancelled)
{
    size_t i;
    if (job->request.command == XFU_COMMAND_LIST || job->retrieve_password || !ui->listed_count || !ui->file_types_path || strcmp(ui->file_types_path, job->archive_path))
        return 0;
    if (job->have_file_types && ui->members_type.type != XX_FILE_TYPE_UNKNOWN) {
        for (i = 0; i < job->type_count && !handle_equal(job->file_types[i], ui->members_type); ++i) {
        }
        if (i == job->type_count) return 0;
    }
    if (job->entry_count > ui->listed_count) return 0;
    if ((job->read_all || (!cancelled && job->result == 0)) && ui->listed_count != job->entry_count) return 0;
    for (i = 0; i < job->entry_count; ++i) {
        const xfu_entry *listed = &ui->listed_entries[i], *read = &job->entries[i];
        if (!listed->name || !read->name || strcmp(listed->name, read->name) || listed->unpacked_size != read->unpacked_size ||
            listed->packed_size != read->packed_size || listed->is_encrypted != read->is_encrypted || listed->is_directory != read->is_directory ||
            strcmp(listed->modified, read->modified) || strcmp(listed->attributes, read->attributes))
            return 0;
    }
    return 1;
}

/* A type picked from the list reads the file as that type; the reader that
 * serves it can know fewer of the file's interpretations than the one that
 * offered them (a .tar.lz4 read as LZ4). The list keeps offering them. */
static void keep_offered_types(const ui_state *ui, ui_job *job)
{
    size_t i, j;
    if (job->request.handle.type == XX_FILE_TYPE_UNKNOWN || !ui->file_types_path || strcmp(ui->file_types_path, job->archive_path) ||
        job->type_count >= ui->file_type_count)
        return;
    for (i = 0; i < job->type_count && !handle_equal(job->file_types[i], job->selected_type); ++i) {
    }
    if (i == job->type_count) return; /* The pick does not fit the file. */
    for (i = 0; i < job->type_count; ++i) {
        for (j = 0; j < ui->file_type_count && !handle_equal(ui->offered_types[j], job->file_types[i]); ++j) {
        }
        if (j == ui->file_type_count) return;
    }
    {
        xx_unpack_handle_t *copy = (xx_unpack_handle_t *)malloc(ui->file_type_count * sizeof(*copy));
        if (!copy) {
            job->memory_error = 1;
            return;
        }
        memcpy(copy, ui->offered_types, ui->file_type_count * sizeof(*copy));
        free(job->file_types);
        job->file_types = copy;
        job->type_count = ui->file_type_count;
    }
}

/* How far (0..1000) the first busy level below the job's own that knows
 * its total has come, in the worker's last snapshot, and its label: the
 * bytes a reader has read. -1 when there is none. Under the job's lock,
 * which also guards overall_level once the worker runs. */
static int stream_permille(const ui_job *job, char *label, size_t size)
{
    int i;
    for (i = 0; i < XX_PD_LEVELS; ++i) {
        const xx_pd_record *record = &job->progress_snapshot.records[i];
        if (i == job->overall_level || !record->is_busy || !record->total) continue;
        snprintf(label, size, "%.*s", (int)sizeof(record->status), record->status);
        return record->current >= record->total ? 1000 : (int)((long double)record->current * 1000 / record->total);
    }
    return -1;
}

/* The main bar of a running job counts members: it never moves back. A
 * reader's passes over a stream (one that validates it first, then decodes
 * it) each start their bytes again; the status line shows those. */
static void job_bar(ui_state *ui, ui_job *job, int percent)
{
    if (percent <= job->bar_percent) return;
    job->bar_percent = percent;
    xxwidgets_widget_set_value(ui->progress, percent);
}

/* The status line of a running job: the members counted and the member the
 * read path named last, and, while that count cannot move, how far the pass
 * over the stream being read has come (label, percent; -1 for none). */
static void show_job_status(ui_state *ui, ui_job *job, uint64_t completed, uint64_t total, const char *label, int percent)
{
    const char *name = job->status_name ? job->status_name : "";
    /* No ' | ' before a member name that no read path has given yet. */
    const char *separator = name[0] ? " | " : "";
    char *shown = percent >= 0 ? display_text(label[0] ? label : XXTR("Reading archive")) : NULL;
    char stream[320] = "";
    size_t capacity = strlen(name) + sizeof(stream) + 256;
    char *message = (char *)malloc(capacity);
    if (percent >= 0 && shown) snprintf(stream, sizeof(stream), " | %s %d%%", shown, percent);
    free(shown);
    if (!message) return;
    if (!job->status_counted) snprintf(message, capacity, "%s%s", command_started(job->request.command), stream);
    else if (total) snprintf(message, capacity, "%s: %" PRIu64 "/%" PRIu64 "%s%s%s", command_name(job->request.command), completed, total, stream, separator, name);
    else {
        /* "Listing: 12 members", then what is being read. */
        char count[128];
        snprintf(count, sizeof(count), XXTRN("%llu member", "%llu members", completed), (unsigned long long)completed);
        snprintf(message, capacity, "%s: %s%s%s%s", command_name(job->request.command), count, stream, separator, name);
    }
    show_status(ui, message);
    free(message);
}

/* What a finished operation achieved, in a few words. */
static void finished_text(const ui_job *job, char *text, size_t capacity)
{
    static const char *const messages[3][3] = {{XXTR_NOOP("Archive opened."), XXTR_NOOP("Opened, but parts are damaged. See the log."), XXTR_NOOP("Could not open this archive. See the log.")},
                                               {XXTR_NOOP("Test passed. No errors found."), XXTR_NOOP("The test found problems. See the log."), XXTR_NOOP("Could not test this archive. See the log.")},
                                               {XXTR_NOOP("Extraction finished."), XXTR_NOOP("Extracted, with problems. See the log."), XXTR_NOOP("Could not extract. See the log.")}};
    int command = job->request.command == XFU_COMMAND_TEST ? 1 : job->request.command == XFU_COMMAND_EXTRACT ? 2 : 0;
    int result = job->result == 0 ? 0 : job->result == 1 ? 1 : 2;
    const char *folder = job->output_dir, *part;
    if (command == 2 && !result && folder) {
        for (part = folder; *part; ++part)
            if ((*part == '/' || *part == '\\') && part[1]) folder = part + 1;
        /* A longer name would not fit beside the file count. */
        if (folder[0] && strlen(folder) <= 24) {
            snprintf(text, capacity, XXTRF("Extracted to %s"), folder);
            return;
        }
    }
    snprintf(text, capacity, "%s", XXTR(messages[command][result]));
}

#ifdef __APPLE__
static int reveal_path(ui_state *ui, const char *path)
{
    if (ui->gui_smoke) {
        /* A check must not open Finder windows. */
        free(ui->smoke_revealed);
        ui->smoke_revealed = copy_text(path);
        return access(path, F_OK) == 0;
    }
    return xfu_native_shell_reveal(path);
}

/* The menu's check marks and the message of an empty window. */
static void sync_shell(ui_state *ui)
{
    if (!ui->shell) return;
    xfu_native_shell_set_checked(ui->shell, XFU_SHELL_ADVANCED, ui->advanced_visible);
    xfu_native_shell_set_checked(ui->shell, XFU_SHELL_FORCE, ui->force_enabled);
    xfu_native_shell_set_checked(ui->shell, XFU_SHELL_LOG, ui->log_visible);
    if (ui->hint_shown != (!ui->listed_count && !ui->busy && !archive_actions(ui))) {
        ui->hint_shown = !ui->hint_shown;
        xfu_native_shell_set_hint(ui->shell, ui->members, ui->hint_shown ? XXTR("Drop an archive here\nor choose Open to pick one") : NULL);
    }
    xfu_native_shell_sync(ui->shell);
}
#endif

static void drain_job(ui_state *ui)
{
    ui_job *job = ui->job;
    char *current = NULL;
    uint64_t completed, total;
    int done, changed, cancelled, encrypted, permille, stream_percent, display_ok = 1, retrieval_current = 1, retrieval_result = 2;
    xfu_encryption_status blocked;
    int notify_encryption = 0, encryption_changed = 0;
    char stream_label[sizeof(job->progress_snapshot.records[0].status) + 1] = "";
    if (!job) return;
    mutex_lock(&job->mutex);
    completed = job->completed;
    total = job->total;
    changed = job->progress_changed;
    if (changed) current = copy_text(job->current_name);
    job->progress_changed = 0;
    done = job->done;
    cancelled = job->cancel_requested;
    encrypted = job->encryption_detected;
    blocked = job->encryption_blocked;
    permille = stream_permille(job, stream_label, sizeof(stream_label));
    mutex_unlock(&job->mutex);
    if (encrypted && !ui->archive_encrypted) {
        char *path = widget_text(ui->archive_path);
        if (path && !strcmp(path, job->archive_path)) {
            set_encryption_marker(ui, 1);
            encryption_changed = 1;
        }
        free(path);
    }
    /* After done was read: a finished job has logged everything by then. */
    drain_logs(ui, job);
    if (!done) show_detected_types(ui, job);
    if (!job->status_since || completed != job->status_completed) {
        job->status_completed = completed;
        job->status_since = progress_clock();
    }
    /* One member, or a count not known yet (a compressed TAR is decoded
     * before its walk): the count cannot move, the bytes read can. So for a
     * count that has not moved for a while (a solid 7-Zip folder is decoded
     * whole at its first file, a large member is read). */
    stream_percent = !done && !cancelled && permille >= 0 && (!total || (total == 1 && !completed) || progress_clock() - job->status_since >= 500)
                         ? (permille >= 990 ? 99 : permille / 10)
                         : -1;
    if (changed) {
        /* A call without a name keeps the member named last. */
        if (current) {
            free(job->status_name);
            job->status_name = current;
            current = NULL;
        }
        job->status_counted = 1;
    }
    if (!cancelled && (changed || encryption_changed || stream_percent != job->status_percent)) {
        job->status_percent = stream_percent;
        show_job_status(ui, job, completed, total, stream_label, stream_percent);
    }
    if (changed && !cancelled && total) job_bar(ui, job, completed >= total ? 100 : (int)((long double)completed * 100 / total));
    free(current);
    if (!done) return;
    job_join(job);
    {
        char *path = widget_text(ui->archive_path);
        int current_archive = path && !strcmp(path, job->archive_path);
        free(path);
        if (current_archive) {
            /* The same path may now hold a different, plain archive. A
             * completed ordinary listing is authoritative for its marker. */
            if (encrypted || (job->request.command == XFU_COMMAND_LIST && job->result == 0)) set_encryption_marker(ui, encrypted);
            notify_encryption = encrypted && !cancelled && !ui->closing;
        }
    }
    if (job->retrieve_password) {
        char *path = widget_text(ui->archive_path);
        retrieval_current = path && !strcmp(path, job->archive_path) && ui->password_archive_revision == job->retrieve_revision;
        free(path);
    }
    if (job->have_file_types) keep_offered_types(ui, job);
    if ((!job->retrieve_password || (job->result == 0 && !cancelled && retrieval_current)) && job->have_file_types && !populate_file_types(ui, job)) {
        append_log(ui, XXTR("Could not display the detected file types."));
        job->result = 2;
        display_ok = 0;
    }
    if (ui->startup_handle_pending) {
        ui->startup_handle_pending = 0;
        /* A startup selection follows the same controller path as a real
         * combobox choice. Smoke mode verifies the actual widget value too,
         * so a successful extraction cannot hide a different selected handle. */
        if (ui->smoke && ui->startup_handle.type != XX_FILE_TYPE_UNKNOWN && job->result != 2) {
            xx_var value = {0};
            if (!handle_equal(job->request.handle, ui->startup_handle) || !job->have_file_types || !handle_equal(job->selected_type, ui->startup_handle) ||
                !handle_equal(ui->selected_type, ui->startup_handle) || xxwidgets_combobox_get_current(ui->file_type, &value) != XXWIDGETS_OK ||
                value.type != XX_VAR_TYPE_UINT32 || value.val.u32 != (uint32_t)ui->startup_handle.type) {
                fputs("Startup unpack handle: controller/combobox selection mismatch.\n", stderr);
                append_log(ui, XXTR("Could not select the requested unpack handle."));
                job->result = 2;
            } else fprintf(stderr, "Startup unpack handle: %s (%u)\n", unpack_handle_label(ui->startup_handle), (unsigned)ui->startup_handle.type);
        }
    }
    /* No Test or Extract for a type the run found is not an archive. */
    if (job->not_archive && ui->file_types_path && !strcmp(ui->file_types_path, job->archive_path) && handle_equal(ui->selected_type, job->selected_type))
        ui->selected_not_archive = 1;
    if ((!job->retrieve_password || (job->result == 0 && !cancelled && retrieval_current)) && !job->request.extract_selected && !keep_listing(ui, job, cancelled)) {
        /* A password retrieval, or a complete Test/Extract of an archive
         * changed on disk, lists the archive on screen again: keep the folder
         * and the current row the user had, or no current row (a recovered
         * member's folder wins later). Open starts at the root, and so does a
         * partial relisting. */
        int browser = xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER;
        int keep = (job->retrieve_password || (job->request.command != XFU_COMMAND_LIST && !cancelled && job->read_all)) && ui->members_archive &&
                   !strcmp(ui->members_archive, job->archive_path) && ui->listed_count;
        size_t occurrence = 0;
        int current_directory = 0;
        char *directory = keep && browser ? copy_text(xxwidgets_archivebrowser_directory(ui->members)) : NULL;
        char *current = keep ? current_member_path(ui, &occurrence, &current_directory) : NULL;
        if (!populate_members(ui, job)) {
            /* Only the view failed: a Test or Extract keeps its own result. */
            append_log(ui, XXTR("Could not display archive members."));
            display_ok = 0;
            if (job->request.command == XFU_COMMAND_LIST) job->result = 2;
        } else if (keep) {
            /* A folder that is gone leaves the root shown, with its first row. */
            int restored = !directory || !directory[0] || xxwidgets_archivebrowser_set_directory(ui->members, directory) == XXWIDGETS_OK;
            if (current) select_member_path(ui, current, occurrence, current_directory);
            else if (browser && restored) xxwidgets_archivebrowser_set_selection(ui->members, NULL, 0);
            update_metadata(ui);
        }
        free(directory);
        free(current);
    }
    if (cancelled) show_status(ui, job->request.command == XFU_COMMAND_EXTRACT ? XXTR("Cancelled. Completed files are kept.") : XXTR("Cancelled."));
    else if (!job->retrieve_password && job->request.command == XFU_COMMAND_LIST && job->have_file_types &&
             (job->not_archive || (!job->type_count && job->result != 2)) && !job->memory_error && display_ok) {
        char friendly[256];
        snprintf(friendly, sizeof(friendly), XXTRF("%s: no archive members."), job->not_archive ? xx_format_file_type_to_string(job->not_archive_type) : XXTR("No unpacker"));
        show_status(ui, friendly);
        job->result = 0;
        xxwidgets_widget_set_value(ui->progress, 0);
    } else {
        char finished[256];
        finished_text(job, finished, sizeof(finished));
        show_status(ui, finished);
        if (job->result == 0) xxwidgets_widget_set_value(ui->progress, 100);
    }
    if (job->result != 0 && desktop_shell(ui) && xxwidgets_settings_get_bool(ui->settings, UI_SETTING_LOG_ON_ERROR, 1)) ui->log_visible = 1;
#ifdef __APPLE__
    if (desktop_shell(ui) && job->request.command == XFU_COMMAND_EXTRACT && !cancelled && job->result != 2 && job->output_dir) {
        free(ui->last_output);
        ui->last_output = copy_text(job->output_dir);
        if (xxwidgets_settings_get_bool(ui->settings, UI_SETTING_SHOW_FOLDER, 0)) reveal_path(ui, ui->last_output);
    }
#endif
#ifdef __APPLE__
    if (desktop_shell(ui) && job->request.command == XFU_COMMAND_LIST && !job->retrieve_password && !cancelled && job->result == 0 && ui->listed_count)
        remember_recent(ui, job->archive_path);
#endif
    if (job->retrieve_password) {
        if (!retrieval_current) show_status(ui, XXTR("Archive changed; password result discarded."));
        else if (cancelled) show_status(ui, XXTR("Password retrieval cancelled; existing input kept."));
        else if (job->result != 0) show_status(ui, XXTR("Password retrieval failed; existing input kept."));
        else retrieval_result = finish_password_retrieval(ui, job);
    }
    if (ui->password_smoke == 3 && job->retrieve_password) smoke_retrieval_finished(ui, job, retrieval_result);
    if ((ui->password_smoke == 1 || ui->password_smoke == 2) && job->result == 0) {
        if (job->request.command == XFU_COMMAND_LIST) {
            if (!smoke_password_listing(ui)) {
                fputs("Password smoke: editor, selection or archive lifecycle failed.\n", stderr);
                job->result = 2;
            } else if (ui->password_smoke == 1 && ui->password_smoke_stage == 0) {
                ui->password_smoke_stage = 1;
                ui->pending_command = XFU_COMMAND_LIST;
            } else {
                ui->password_smoke_stage = 2;
                ui->pending_command = XFU_COMMAND_TEST;
            }
        } else if (job->request.command == XFU_COMMAND_TEST) {
            ui->password_smoke_stage = 3;
            ui->pending_command = XFU_COMMAND_EXTRACT;
        }
    }
    if (ui->smoke && !(ui->password_smoke == 3 && job->retrieve_password) && (!ui->type_smoke || job->result != 0) &&
        (!ui->password_smoke || job->result != 0 || job->request.command == XFU_COMMAND_EXTRACT ||
         (ui->password_smoke == 3 && job->request.command == XFU_COMMAND_TEST))) {
        ui->exit_code = job->result;
        ui->running = 0;
    }
    /* A verified embedded credential may have been filled while presenting
     * this listing. It suppresses an informational notice, not a blocked
     * operation. Ordinary smoke runs never open an unattended modal dialog. */
    notify_encryption = notify_encryption && (blocked || (!job->request.password && !ui->automatic_password)) && (!ui->smoke || ui->encryption_smoke);
    ui->job = NULL;
    job_destroy(job);
    set_busy(ui, 0);
    if (notify_encryption && !show_encryption_notice(ui, blocked ? blocked : XFU_ENCRYPTION_DETECTED) && ui->smoke) ui->exit_code = 2;
    if (ui->closing) ui->running = 0;
}

#ifndef _WIN32
/* Runs from the main loop: the chooser is modal and cannot open inside an
 * input callback. */
static int browse_file(ui_state *ui, xxwidgets_widget *target)
{
    char *current = widget_text(target), *selected = NULL;
    int accepted = 0;
    xxwidgets_status status;
#ifdef __APPLE__
    if (ui->gui_smoke) {
        /* The system's panel cannot be driven; use the path the check chose. */
        free(current);
        return ui->smoke_choice && xxwidgets_widget_set_text(target, ui->smoke_choice) == XXWIDGETS_OK;
    }
#endif
    status = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN, XXTR("Open archive"), current, &selected, &accepted);
    free(current);
    if (status != XXWIDGETS_OK) {
        show_status(ui, XXTR("Cannot show the file dialog."));
        return 0;
    }
    if (!accepted) return 0;
    status = xxwidgets_widget_set_text(target, selected);
    free(selected);
    /* The field holds UTF-8; a name in another encoding cannot be shown there. */
    if (status == XXWIDGETS_INVALID_ARGUMENT) show_status(ui, XXTR("The selected file name is not valid UTF-8; rename the file to open it here."));
    return status == XXWIDGETS_OK;
}
#endif

#ifdef _WIN32
static char *wide_utf8(const wchar_t *wide)
{
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0, NULL, NULL);
    char *result;
    if (!length) return NULL;
    result = (char *)malloc((size_t)length);
    if (result && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, result, length, NULL, NULL)) {
        free(result);
        result = NULL;
    }
    return result;
}

int xfu_ui_windows_arguments(int *argc, char ***argv)
{
    LPWSTR *wide;
    int count, i;
    char **result;
    *argc = 0;
    *argv = NULL;
    wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide) return 0;
    result = (char **)calloc((size_t)count + 1, sizeof(*result));
    if (!result) {
        LocalFree(wide);
        return 0;
    }
    for (i = 0; i < count; ++i) {
        result[i] = wide_utf8(wide[i]);
        if (!result[i]) {
            xfu_ui_free_arguments(count, result);
            LocalFree(wide);
            return 0;
        }
    }
    LocalFree(wide);
    *argc = count;
    *argv = result;
    return 1;
}

void xfu_ui_free_arguments(int argc, char **argv)
{
    int i;
    for (i = 0; i < argc; ++i) free(argv[i]);
    free(argv);
}

/* The window holds one archive, so each further file dropped on the program
 * icon or the window opens in another instance: "<this exe>" -- "<path>". */
static int open_in_new_window(const char *path)
{
    wchar_t *module, *wide = NULL, *command = NULL;
    size_t at = 0, slashes = 0, i, module_length, path_length;
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    int length, okay = 0;
    DWORD got;
    module = (wchar_t *)malloc(32768 * sizeof(*module));
    if (!module) return 0;
    got = GetModuleFileNameW(NULL, module, 32768);
    if (!got || got >= 32768) goto done;
    length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (length <= 1) goto done;
    wide = (wchar_t *)malloc((size_t)length * sizeof(*wide));
    if (!wide || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length)) goto done;
    module_length = wcslen(module);
    path_length = wcslen(wide);
    command = (wchar_t *)malloc((module_length + 2 * path_length + 16) * sizeof(*command));
    if (!command) goto done;
    command[at++] = L'"';
    memcpy(command + at, module, module_length * sizeof(*command));
    at += module_length;
    memcpy(command + at, L"\" -- \"", 6 * sizeof(*command));
    at += 6;
    /* CommandLineToArgvW quoting: backslashes double only before a quote. */
    for (i = 0; i < path_length; ++i) {
        if (wide[i] == L'\\') ++slashes;
        else {
            if (wide[i] == L'"')
                for (++slashes; slashes; --slashes) command[at++] = L'\\';
            slashes = 0;
        }
        command[at++] = wide[i];
    }
    for (; slashes; --slashes) command[at++] = L'\\';
    command[at++] = L'"';
    command[at] = 0;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if (CreateProcessW(module, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        okay = 1;
    }
done:
    free(command);
    free(wide);
    free(module);
    return okay;
}

static int browse_file(ui_state *ui, xxwidgets_widget *target)
{
    wchar_t path[32768] = L"", filter[128] = L"";
    OPENFILENAMEW dialog;
    char *current = widget_text(target), *selected;
    if (current && current[0]) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, current, -1, path, 32768);
    free(current);
    memset(&dialog, 0, sizeof(dialog));
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = (HWND)xxwidgets_widget_native_handle(ui->window);
    /* "All files", its pattern and an empty string, each with its NUL. */
    if (MultiByteToWideChar(CP_UTF8, 0, XXTR("All files"), -1, filter, 120) > 0) memcpy(filter + wcslen(filter) + 1, L"*.*\0", 5 * sizeof(wchar_t));
    dialog.lpstrFilter = filter[0] ? filter : NULL;
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return 0;
    selected = wide_utf8(path);
    if (selected) {
        xxwidgets_widget_set_text(target, selected);
        free(selected);
        return 1;
    }
    return 0;
}

typedef struct native_folder_start {
    HWND owner;
    const wchar_t *folder; /* preselected folder, or NULL */
} native_folder_start;

static int CALLBACK native_folder_callback(HWND dialog, UINT message, LPARAM parameter, LPARAM data)
{
    const native_folder_start *start = (const native_folder_start *)data;
    (void)parameter;
    if (message == BFFM_INITIALIZED) {
        RECT parent, bounds;
        if (GetWindowRect(start->owner, &parent) && GetWindowRect(dialog, &bounds))
            SetWindowPos(dialog, NULL, parent.left + ((parent.right - parent.left) - (bounds.right - bounds.left)) / 2,
                         parent.top + ((parent.bottom - parent.top) - (bounds.bottom - bounds.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        /* Start beside the archive rather than at the Desktop root. */
        if (start->folder) SendMessageW(dialog, BFFM_SETSELECTIONW, TRUE, (LPARAM)start->folder);
    }
    return 0;
}

/* The archive's folder as a wide string (caller frees), or NULL. */
static wchar_t *archive_folder_wide(ui_state *ui)
{
    char *archive = widget_text(ui->archive_path);
    wchar_t *wide = NULL;
    int length = archive && archive[0] ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, archive, -1, NULL, 0) : 0;
    if (length > 1) wide = (wchar_t *)malloc((size_t)length * sizeof(*wide));
    if (wide && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, archive, -1, wide, length)) {
        DWORD full = GetFullPathNameW(wide, 0, NULL, NULL);
        wchar_t *absolute = full ? (wchar_t *)malloc((size_t)full * sizeof(*absolute)) : NULL;
        wchar_t *cut;
        if (absolute && GetFullPathNameW(wide, full, absolute, NULL) && (cut = wcsrchr(absolute, L'\\')) != NULL) {
            cut[cut > absolute && cut[-1] == L':' ? 1 : 0] = 0;
            free(wide);
            wide = absolute;
        } else {
            free(absolute);
            free(wide);
            wide = NULL;
        }
    } else {
        free(wide);
        wide = NULL;
    }
    free(archive);
    return wide;
}

static void native_extract_archive(ui_state *ui, int selected_only)
{
    BROWSEINFOW dialog;
    wchar_t path[MAX_PATH], title[256] = L"";
    PIDLIST_ABSOLUTE selected;
    native_folder_start start;
    HRESULT initialized;
    if (selected_only && !xxwidgets_archivebrowser_selection_count(ui->members)) {
        show_status(ui, XXTR("Select the files to extract first."));
        return;
    }
    /* Options > "Extract into <archive>.unp next to the archive": no dialog. */
    if (xxwidgets_settings_get_bool(ui->settings, UI_SETTING_EXTRACT_BESIDE, 1)) {
        if (set_beside_output(ui)) {
            ui->pending_extract_selected = selected_only;
            ui->pending_command = XFU_COMMAND_EXTRACT;
        }
        return;
    }
    initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    memset(&dialog, 0, sizeof(dialog));
    dialog.hwndOwner = (HWND)xxwidgets_widget_native_handle(ui->window);
    start.owner = dialog.hwndOwner;
    start.folder = archive_folder_wide(ui);
    MultiByteToWideChar(CP_UTF8, 0, selected_only ? XXTR("Extract the selected files and folders to this folder:") : XXTR("Extract the entire archive to this folder:"), -1,
                        title, 256);
    dialog.lpszTitle = title;
    dialog.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    dialog.lpfn = native_folder_callback;
    dialog.lParam = (LPARAM)&start;
    selected = SHBrowseForFolderW(&dialog);
    if (selected) {
        if (SHGetPathFromIDListW(selected, path)) {
            char *destination = wide_utf8(path);
            if (destination) {
                xxwidgets_widget_set_text(ui->output_dir, destination);
                free(destination);
                ui->pending_extract_selected = selected_only;
                ui->pending_command = XFU_COMMAND_EXTRACT;
            }
        }
        CoTaskMemFree(selected);
    }
    free((wchar_t *)start.folder);
    if (SUCCEEDED(initialized)) CoUninitialize();
}

static void native_copy_path(ui_state *ui)
{
    xxwidgets_archive_browser_entry entry;
    size_t source;
    int length;
    HGLOBAL memory;
    wchar_t *wide;
    if (xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry) != XXWIDGETS_OK || !entry.path) return;
    length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, entry.path, -1, NULL, 0);
    if (!length) return;
    memory = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)length * sizeof(*wide));
    wide = memory ? (wchar_t *)GlobalLock(memory) : NULL;
    if (!wide) {
        if (memory) GlobalFree(memory);
        return;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, entry.path, -1, wide, length);
    GlobalUnlock(memory);
    if (OpenClipboard((HWND)xxwidgets_widget_native_handle(ui->window))) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, memory)) memory = NULL;
        CloseClipboard();
    }
    if (memory) GlobalFree(memory);
    else show_status(ui, XXTR("Path copied."));
}

#endif

#ifdef __APPLE__
static int open_in_new_window(const char *path)
{
    return xfu_native_shell_open_window(path);
}

static void native_extract_archive(ui_state *ui, int selected_only)
{
    char *current, *selected = NULL;
    int accepted = 0;
    if (selected_only && !xxwidgets_archivebrowser_selection_count(ui->members)) {
        show_status(ui, XXTR("Select the files to extract first."));
        return;
    }
    /* Options > "Extract into <archive>.unp next to the archive": no dialog. */
    if (xxwidgets_settings_get_bool(ui->settings, UI_SETTING_EXTRACT_BESIDE, 1)) {
        if (set_beside_output(ui)) {
            ui->pending_extract_selected = selected_only;
            ui->pending_command = XFU_COMMAND_EXTRACT;
        }
        return;
    }
    if (ui->gui_smoke) {
        selected = ui->smoke_choice ? copy_text(ui->smoke_choice) : NULL;
        accepted = selected != NULL;
    } else {
        xxwidgets_status status;
        /* Start beside the archive: the chooser opens a file's folder. */
        current = widget_text(ui->archive_path);
        status = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_FOLDER, selected_only ? XXTR("Extract the selected files to") : XXTR("Extract the archive to"), current,
                                       &selected, &accepted);
        free(current);
        if (status != XXWIDGETS_OK) {
            show_status(ui, XXTR("Cannot show the folder dialog."));
            return;
        }
    }
    if (!accepted) return;
    if (xxwidgets_widget_set_text(ui->output_dir, selected) == XXWIDGETS_OK) {
        ui->pending_extract_selected = selected_only;
        ui->pending_command = XFU_COMMAND_EXTRACT;
    } else show_status(ui, XXTR("The selected folder name is not valid UTF-8; choose another folder."));
    free(selected);
}

static void native_copy_path(ui_state *ui)
{
    xxwidgets_archive_browser_entry entry;
    size_t source;
    if (xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry) != XXWIDGETS_OK || !entry.path) {
        show_status(ui, XXTR("Select a file first."));
        return;
    }
    if (ui->gui_smoke) {
        /* A check must not replace what the user has on the clipboard. */
        free(ui->smoke_copied);
        ui->smoke_copied = copy_text(entry.path);
    } else if (xxwidgets_clipboard_set_text(ui->window, entry.path) != XXWIDGETS_OK) {
        show_status(ui, XXTR("Cannot copy the path."));
        return;
    }
    show_status(ui, XXTR("Path copied."));
}

/* Puts an opened archive at the top of File > Open recent. The file is read
 * again first: another window may have added to it. */
static void remember_recent(ui_state *ui, const char *path)
{
    char *absolute;
    const char *shown;
    if (!xxwidgets_settings_get_bool(ui->settings, UI_SETTING_RECENT, 1)) return;
    absolute = realpath(path, NULL);
    shown = absolute && utf8_text(absolute) ? absolute : path;
    if (ui->recent) {
        if (ui->recent_path) (void)xxwidgets_recent_files_load(ui->recent, ui->recent_path);
        if (xxwidgets_recent_files_add(ui->recent, shown) == XXWIDGETS_OK && ui->recent_path) (void)xxwidgets_recent_files_save(ui->recent, ui->recent_path);
        xfu_native_shell_set_recent(ui->shell, ui->recent);
    }
    free(absolute);
}

static void run_recent_action(ui_state *ui, int action)
{
    size_t index = xxwidgets_recent_files_menu_index(ui->recent, XFU_SHELL_RECENT_FIRST, action);
    if (ui->job || ui->closing || !ui->recent) return;
    if (action == XFU_SHELL_RECENT_CLEAR) {
        xxwidgets_recent_files_clear(ui->recent);
        show_status(ui, XXTR("Recent files cleared."));
    } else if (index != SIZE_MAX) {
        const char *path = xxwidgets_recent_files_get(ui->recent, index);
        if (path && access(path, F_OK) == 0) {
            if (xxwidgets_widget_set_text(ui->archive_path, path) == XXWIDGETS_OK) ui->pending_command = XFU_COMMAND_LIST;
            return;
        }
        (void)xxwidgets_recent_files_remove(ui->recent, index);
        show_status(ui, XXTR("The file no longer exists; removed from the recent files."));
    } else return;
    if (ui->recent_path && xxwidgets_recent_files_save(ui->recent, ui->recent_path) != XXWIDGETS_OK) show_status(ui, XXTR("Cannot save the recent files."));
    xfu_native_shell_set_recent(ui->shell, ui->recent);
}
#endif

#ifdef XFU_DESKTOP_SHELL
static void native_information(ui_state *ui)
{
    char *archive = widget_text(ui->archive_path);
    xxwidgets_archive_browser_entry entry;
    xfu_entry selected;
    const xfu_entry *selection = NULL;
    size_t source;
    char *message;
    if (!archive) return;
    if (!archive[0]) {
        free(archive);
        show_status(ui, XXTR("Open an archive first."));
        return;
    }
    if (xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry) == XXWIDGETS_OK && entry.path) {
        memset(&selected, 0, sizeof(selected));
        selected.unpacked_size = selected.packed_size = -1;
        source = browser_listed(ui, source);
        /* Explicit members retain the owned display properties. Synthesized
         * directory rows have no source metadata or password of their own. */
        if (source < ui->listed_count) selected = ui->listed_entries[source];
        selected.name = entry.path;
        selected.is_directory = entry.is_directory != 0;
        if ((entry.flags & XXWIDGETS_ARCHIVE_SIZE_KNOWN) && entry.size <= INT64_MAX) selected.unpacked_size = (int64_t)entry.size;
        if ((entry.flags & XXWIDGETS_ARCHIVE_PACKED_SIZE_KNOWN) && entry.packed_size <= INT64_MAX) selected.packed_size = (int64_t)entry.packed_size;
        if (source >= ui->listed_count) {
            snprintf(selected.modified, sizeof(selected.modified), "%s", entry.modified ? entry.modified : "");
            snprintf(selected.attributes, sizeof(selected.attributes), "%s", entry.attributes ? entry.attributes : "");
        }
        selection = &selected;
    }
    /* Selection and listing pointers are borrowed only until this synchronous
     * formatter returns; the modal dialog receives its own complete text. */
    message = xfu_information_text_translated(archive, ui->listed_entries, ui->listed_count, selection, ui->advanced_visible != 0, xxwidgets_tr_format);
    if (message) {
        xfu_native_shell_information(ui->window, message);
        free(message);
    } else show_status(ui, XXTR("Cannot allocate archive information."));
    free(archive);
}

static void native_action(void *user, xfu_shell_action action, const char *path)
{
    ui_state *ui = (ui_state *)user;
    if (action == XFU_SHELL_OPEN_PATH || action == XFU_SHELL_OPEN_NEW_WINDOW) {
        if (ui->closing || !path) return;
        /* While a job runs, a dropped file opens in a window of its own. */
        if (action == XFU_SHELL_OPEN_PATH && !ui->job && ui->pending_command == XFU_COMMAND_NONE) {
            xxwidgets_widget_set_text(ui->archive_path, path);
            ui->pending_command = XFU_COMMAND_LIST;
        } else if (!open_in_new_window(path)) show_status(ui, XXTR("Cannot open the dropped file in a new window."));
    } else ui->pending_action = action;
}

#ifdef __APPLE__
static void select_members(ui_state *ui, int all)
{
    size_t i, count = all ? xxwidgets_archivebrowser_visible_count(ui->members) : 0;
    size_t *rows = count ? (size_t *)malloc(count * sizeof(*rows)) : NULL;
    if (count && !rows) return;
    for (i = 0; i < count; ++i) rows[i] = i;
    (void)xxwidgets_archivebrowser_set_selection(ui->members, rows, count);
    free(rows);
    update_metadata(ui);
}

/* The commands only the macOS menu bar has; 0 for any other. */
static int run_menu_action(ui_state *ui, xfu_shell_action action)
{
    char *text;
    switch (action) {
        case XFU_SHELL_ADVANCED: change_advanced(ui, !ui->advanced_visible); return 1;
        case XFU_SHELL_FORCE: change_force(ui, !ui->force_enabled); return 1;
        case XFU_SHELL_SELECT_ALL:
        case XFU_SHELL_SELECT_NONE:
            if (!ui->job) select_members(ui, action == XFU_SHELL_SELECT_ALL);
            return 1;
        case XFU_SHELL_GET_PASSWORD: (void)queue_password_retrieval(ui); return 1;
        case XFU_SHELL_CLEAR_LOG: xxwidgets_listbox_clear(ui->log); return 1;
        case XFU_SHELL_REVEAL_ARCHIVE:
            text = widget_text(ui->archive_path);
            if (!text || !text[0]) show_status(ui, XXTR("Open an archive first."));
            else if (!reveal_path(ui, text)) show_status(ui, XXTR("The archive is no longer there."));
            free(text);
            return 1;
        case XFU_SHELL_REVEAL_OUTPUT:
            if (!ui->last_output) show_status(ui, XXTR("Nothing has been extracted yet."));
            else if (!reveal_path(ui, ui->last_output)) show_status(ui, XXTR("The extracted files are no longer there."));
            return 1;
        case XFU_SHELL_SHORTCUTS:
        {
            int accepted = 0;
            xxwidgets_status status;
            if (ui->job) return 1;
            status = xxwidgets_shortcut_set_edit(&ui->shortcuts, ui->window, ui->settings, UI_SETTING_SHORTCUTS, &accepted);
            if (accepted && !install_native_shortcuts(ui)) status = XXWIDGETS_PLATFORM_ERROR;
            if (status != XXWIDGETS_OK) show_status(ui, XXTR("Cannot change or save the keyboard shortcuts."));
            else if (accepted) show_status(ui, XXTR("Keyboard shortcuts saved."));
            return 1;
        }
        default: return 0;
    }
}
#endif

static void run_native_action(ui_state *ui)
{
    xfu_shell_action action = ui->pending_action;
    ui->pending_action = 0;
#ifdef __APPLE__
    if ((int)action >= XFU_SHELL_RECENT_FIRST) {
        run_recent_action(ui, (int)action);
        return;
    }
#endif
#ifdef __APPLE__
    if (run_menu_action(ui, action)) return;
#endif
    if (action == XFU_SHELL_QUIT) {
        ui->closing = 1;
        if (ui->job) cancel_job(ui);
        else ui->running = 0;
        return;
    }
    if (action == XFU_SHELL_CANCEL) {
        cancel_job(ui);
        return;
    }
    if (action == XFU_SHELL_OPTIONS) {
        show_options(ui);
        return;
    }
    if (action == XFU_SHELL_LOG) {
        int visible = !ui->log_visible;
        if (xxwidgets_settings_set_bool(ui->settings, UI_SETTING_LOG, visible) == XXWIDGETS_OK) {
            ui->log_visible = visible;
            layout(ui, ui->columns, ui->rows);
        } else show_status(ui, XXTR("Cannot save the operation log setting."));
        return;
    }
    if (action == XFU_SHELL_COPY) {
        native_copy_path(ui);
        return;
    }
    if (action == XFU_SHELL_INFO) {
        native_information(ui);
        return;
    }
    if (action == XFU_SHELL_FORMATS) {
        show_supported_types(ui);
        return;
    }
    if (action == XFU_SHELL_ABOUT) {
        if (xxwidgets_about_dialog_show(ui->about, ui->window) != XXWIDGETS_OK) show_status(ui, XXTR("Cannot show the About dialog."));
        return;
    }
    if (ui->job || ui->closing) return;
    if (!archive_actions(ui) && (action == XFU_SHELL_EXTRACT || action == XFU_SHELL_EXTRACT_SELECTED || action == XFU_SHELL_TEST)) {
        char message[256];
        if (ui->selected_type.type == XX_FILE_TYPE_UNKNOWN) snprintf(message, sizeof(message), "%s", XXTR("Open an archive with a supported unpacker first."));
        else snprintf(message, sizeof(message), XXTRF("%s cannot be opened as an archive. Choose another unpacker."), unpack_handle_label(ui->selected_type));
        show_status(ui, message);
        return;
    }
    if (action == XFU_SHELL_EXTRACT || action == XFU_SHELL_TEST || action == XFU_SHELL_REFRESH) {
        char *path = widget_text(ui->archive_path);
        int present = path && path[0];
        free(path);
        if (!present) {
            show_status(ui, XXTR("Open an archive first."));
            return;
        }
    }
    if (action == XFU_SHELL_OPEN) {
        if (browse_file(ui, ui->archive_path)) ui->pending_command = XFU_COMMAND_LIST;
    } else if (action == XFU_SHELL_EXTRACT) native_extract_archive(ui, 0);
    else if (action == XFU_SHELL_EXTRACT_SELECTED) native_extract_archive(ui, 1);
    else if (action == XFU_SHELL_TEST) ui->pending_command = XFU_COMMAND_TEST;
    else if (action == XFU_SHELL_REFRESH) ui->pending_command = XFU_COMMAND_LIST;
    else if (action == XFU_SHELL_ROOT) {
        xxwidgets_archivebrowser_set_directory(ui->members, "");
        update_metadata(ui);
    } else if (action == XFU_SHELL_UP) {
        xxwidgets_archivebrowser_up(ui->members);
        update_metadata(ui);
    } else if (action == XFU_SHELL_ENTER_FOLDER) {
        xxwidgets_archive_browser_entry entry;
        size_t source;
        if (xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry) == XXWIDGETS_OK && entry.path && entry.is_directory) {
            xxwidgets_archivebrowser_set_directory(ui->members, entry.path);
            update_metadata(ui);
        }
    }
}
#ifdef __APPLE__
/* The sequence with Command in place of Ctrl, however and wherever that is
 * written ("Shift+control+E"); one that names Command itself stays. */
static int command_sequence(const char *sequence, char *text, size_t capacity)
{
    unsigned int key, modifiers;
    size_t used = 0;
    if (strlen(sequence) >= capacity) return 0;
    if (xxwidgets_shortcut_parse(sequence, &key, &modifiers) != XXWIDGETS_OK || (modifiers & XXWIDGETS_MOD_META) || !(modifiers & XXWIDGETS_MOD_CTRL)) {
        strcpy(text, sequence);
        return 1;
    }
    while (*sequence) {
        size_t length = strcspn(sequence, "+"), start = strspn(sequence, " \t"), end = length;
        while (end > start && (sequence[end - 1] == ' ' || sequence[end - 1] == '\t')) --end;
        if (sequence[length] && ((end - start == 4 && !strncasecmp(sequence + start, "Ctrl", 4)) || (end - start == 7 && !strncasecmp(sequence + start, "Control", 7)))) {
            memcpy(text + used, "Cmd", 3);
            used += 3;
        } else {
            memcpy(text + used, sequence, length);
            used += length;
        }
        sequence += length;
        if (*sequence) text[used++] = *sequence++;
    }
    text[used] = 0;
    return 1;
}

#endif

/* The commands with shortcuts. The standard keys of this computer are these,
 * or those of shortcuts.ini beside the program; the user's own, chosen in
 * Options, are kept in the settings over them. */
static const xxwidgets_shortcut_command shell_commands[UI_SHORTCUT_COUNT] = {{"open", XXTR_NOOP("Open"), "Ctrl+O", XFU_SHELL_OPEN},
                                                                            {"extract", XXTR_NOOP("Extract"), "Ctrl+E", XFU_SHELL_EXTRACT},
                                                                            {"extract_selected", XXTR_NOOP("Extract selected"), "Ctrl+Shift+E", XFU_SHELL_EXTRACT_SELECTED},
                                                                            {"test", XXTR_NOOP("Test"), "Ctrl+T", XFU_SHELL_TEST},
                                                                            {"copy_path", XXTR_NOOP("Copy path"), "Ctrl+Shift+C", XFU_SHELL_COPY},
                                                                            {"information", XXTR_NOOP("Information"), "Alt+Enter", XFU_SHELL_INFO},
                                                                            {"log", XXTR_NOOP("Operation log"), "Ctrl+L", XFU_SHELL_LOG},
                                                                            {"cancel", XXTR_NOOP("Cancel"), "Escape", XFU_SHELL_CANCEL},
                                                                            {"root", XXTR_NOOP("Go to the archive root"), "Ctrl+Home", XFU_SHELL_ROOT},
                                                                            {"refresh", XXTR_NOOP("Refresh"), "F5", XFU_SHELL_REFRESH},
                                                                            {"options", XXTR_NOOP("Options"), "Ctrl+Comma", XFU_SHELL_OPTIONS},
                                                                            {"about", XXTR_NOOP("About"), "F1", XFU_SHELL_ABOUT},
                                                                            {"quit", XXTR_NOOP("Quit"), "Ctrl+Q", XFU_SHELL_QUIT}};

/* A standard key as this system writes it: shortcuts.ini is shared with
 * Windows, whose Ctrl is the Command key on macOS. */
static int set_standard_key(ui_state *ui, size_t index, const char *sequence)
{
#ifdef __APPLE__
    if (!command_sequence(sequence, ui->standard_keys[index], sizeof(ui->standard_keys[index]))) return 0;
#else
    if (strlen(sequence) >= sizeof(ui->standard_keys[index])) return 0;
    strcpy(ui->standard_keys[index], sequence);
#endif
    ui->shortcut_commands[index] = shell_commands[index];
    ui->shortcut_commands[index].sequence = ui->standard_keys[index];
    return 1;
}

static int load_shortcuts(ui_state *ui)
{
    return xxwidgets_shortcut_set_load(&ui->shortcuts, ui->shortcut_commands, UI_SHORTCUT_COUNT, ui->settings, UI_SETTING_SHORTCUTS) == XXWIDGETS_OK;
}

/* shortcuts.ini beside the program; the caller frees it. */
static char *shortcuts_file(void)
{
#ifdef __APPLE__
    return xfu_native_shell_shortcuts_path();
#else
    wchar_t *path = (wchar_t *)calloc(32768, sizeof(*path)), *slash;
    char *utf8 = NULL;
    if (path) {
        DWORD length = GetModuleFileNameW(NULL, path, 32768);
        slash = length && length < 32768 ? wcsrchr(path, L'\\') : NULL;
        if (slash && (size_t)(slash - path) + 15 < 32768) {
            wcscpy(slash + 1, L"shortcuts.ini");
            utf8 = wide_utf8(path);
        }
    }
    free(path);
    return utf8;
#endif
}

static int load_standard_keys(ui_state *ui)
{
    xx_shortcut defaults[UI_SHORTCUT_COUNT];
    xx_shortcuts *loaded = NULL;
    char *path;
    size_t i, j;
    int okay;
    for (i = 0; i < UI_SHORTCUT_COUNT; ++i) {
        defaults[i].action = shell_commands[i].id;
        defaults[i].sequence = shell_commands[i].sequence;
        if (!set_standard_key(ui, i, shell_commands[i].sequence)) return 0;
    }
    if (ui->smoke) return load_shortcuts(ui);
    path = shortcuts_file();
    okay = path && xx_shortcuts_load(path, defaults, UI_SHORTCUT_COUNT, &loaded) == XXFC_OK;
    /* A command the file leaves without a key has none. */
    for (j = 0; okay && j < UI_SHORTCUT_COUNT; ++j) {
        const char *sequence = "";
        for (i = 0; i < xx_shortcuts_count(loaded); ++i)
            if (!strcmp(xx_shortcuts_at(loaded, i)->action, shell_commands[j].id)) sequence = xx_shortcuts_at(loaded, i)->sequence;
        okay = set_standard_key(ui, j, sequence);
    }
    okay = okay && load_shortcuts(ui);
    xx_shortcuts_destroy(loaded);
    free(path);
    if (okay) return 1;
    show_status(ui, XXTR("Cannot apply shortcuts.ini. Using default shortcuts."));
    for (i = 0; i < UI_SHORTCUT_COUNT; ++i)
        if (!set_standard_key(ui, i, shell_commands[i].sequence)) return 0;
    return load_shortcuts(ui);
}

static int install_native_shortcuts(ui_state *ui)
{
    if (xxwidgets_shortcut_set_install(&ui->shortcuts, ui->window, NULL, 0) != XXWIDGETS_OK) return 0;
#ifdef __APPLE__
    {
        /* The menu shows them. */
        xxwidgets_shortcut bindings[UI_SHORTCUT_COUNT];
        size_t i, count = 0;
        for (i = 0; i < ui->shortcuts.count; ++i) {
            if (!ui->shortcuts.keys[i][0]) continue;
            bindings[count].sequence = ui->shortcuts.keys[i];
            bindings[count++].action = ui->shortcuts.commands[i].action;
        }
        xfu_native_shell_set_shortcuts(ui->shell, bindings, count);
    }
#endif
    return 1;
}
#endif

/* Smallest grid the classic layout arranges; smaller windows and terminals
 * are laid out at this size. A native window may be shorter (a 1024x600
 * screen has room for 22 rows): its members list gives up the rows. */
#define CLASSIC_MIN_COLUMNS 76
#define CLASSIC_MIN_ROWS 23
#define NATIVE_MIN_ROWS 20

/* Widths, in cells, of the desktop shell's toolbar and status rows. A cell is
 * as wide as an average letter on Windows but as an "M" on macOS, where the
 * same controls need fewer of them. */
#ifdef __APPLE__
enum { SHELL_MIN_COLUMNS = 74, SHELL_BUTTON = 7, SHELL_CAPTION = 6, SHELL_CHECK = 9, SHELL_PASSWORD_CAPTION = 7, SHELL_GET_PASSWORD = 11, SHELL_STATUS = 28, SHELL_PROGRESS = 20 };
#else
enum { SHELL_MIN_COLUMNS = 96, SHELL_BUTTON = 9, SHELL_CAPTION = 10, SHELL_CHECK = 16, SHELL_PASSWORD_CAPTION = 21, SHELL_GET_PASSWORD = 16, SHELL_STATUS = 37, SHELL_PROGRESS = 27 };
#endif

static void rect(xxwidgets_widget *widget, int x, int y, int width, int height)
{
    xxwidgets_rect bounds = {x, y, width > 0 ? width : 1, height > 0 ? height : 1};
    xxwidgets_widget_set_rect(widget, bounds);
}

#ifdef __APPLE__
static void move_down(ui_state *ui, xxwidgets_widget *widget, int distance, int shorten)
{
    /* From the cells just laid out: an exact frame, once set, stays. */
    xxwidgets_rect cells, frame;
    if (xxwidgets_widget_get_rect(widget, &cells) != XXWIDGETS_OK) return;
    frame.x = (int)(cells.x * ui->cell_width + 0.5);
    frame.y = (int)(cells.y * ui->cell_height + 0.5) + distance;
    frame.width = (int)(cells.width * ui->cell_width + 0.5);
    frame.height = (int)(cells.height * ui->cell_height + 0.5);
    if (shorten && frame.height > 2 * distance) frame.height -= distance;
    (void)xxwidgets_widget_set_frame(widget, frame);
}

/* Rows of whole cells stand too close: the toolbar gets a little air above
 * it, the password row above and below. The member list gives up the room. */
static void add_spacing(ui_state *ui, xxwidgets_widget *const *toolbar, size_t count)
{
    xxwidgets_widget *options[] = {ui->type_label, ui->file_type, ui->advanced, ui->force}, *password[] = {ui->password_label, ui->password, ui->get_password};
    size_t i;
    for (i = 0; i < count; ++i) move_down(ui, toolbar[i], 6, 0);
    for (i = 0; i < sizeof(options) / sizeof(options[0]); ++i) move_down(ui, options[i], i < 2 ? 0 : 5, 0);
    for (i = 0; i < sizeof(password) / sizeof(password[0]); ++i) move_down(ui, password[i], 14, 0);
    move_down(ui, ui->members, 24, 1);
}
#endif

/* The columns a control needs for its caption: base in English, for which
 * the layout is made, and more for a longer translation. */
static int caption_columns(const ui_state *ui, xxwidgets_widget *widget, int base)
{
    xxwidgets_metrics metrics;
    int width, height, needed;
    if (!ui->translated || xxwidgets_app_get_metrics(ui->app, &metrics) != XXWIDGETS_OK || metrics.cell_width < 1 ||
        xxwidgets_widget_get_preferred_size(widget, &width, &height) != XXWIDGETS_OK)
        return base;
    /* A cell more: cells are not whole units everywhere. */
    needed = metrics.unit_is_cell ? width : (width + metrics.cell_width - 1) / metrics.cell_width + 1;
    return needed > base ? needed : base;
}

/* Widths for controls in a row of the given columns, a column between them:
 * the needed ones, or the base ones when those do not fit. */
static void row_columns(const ui_state *ui, xxwidgets_widget *const *widgets, const int *base, int count, int columns, int *widths)
{
    int i, total = count - 1;
    for (i = 0; i < count; ++i) total += widths[i] = caption_columns(ui, widgets[i], base[i]);
    if (total > columns)
        for (i = 0; i < count; ++i) widths[i] = base[i];
}

static void layout(ui_state *ui, int columns, int rows)
{
    int extra, archive_height, log_height, details_height, gap, metadata_y, progress_y, members_width;
    int native_browse = ui->backend == XXWIDGETS_BACKEND_NATIVE;
    int browse_width;
    if (desktop_shell(ui)) {
        xxwidgets_widget *hidden[] = {ui->archive_label, ui->archive_path, ui->archive_browse, ui->output_label, ui->output_dir,   ui->members_label, ui->quit,
                                      ui->help,          ui->log_toggle,   ui->cancel,         ui->options,      ui->about_button, ui->formats_button};
        xxwidgets_widget *toolbar[] = {ui->open, ui->extract, ui->test, ui->copy_path, ui->info};
        size_t i;
        int log_rows, detail_rows, button = SHELL_BUTTON, caption, password_caption, get_password;
        if (columns < SHELL_MIN_COLUMNS) columns = SHELL_MIN_COLUMNS;
        if (rows < 20) rows = 20;
        ui->columns = columns;
        ui->rows = rows;
        for (i = 0; i < sizeof(hidden) / sizeof(hidden[0]); ++i) xxwidgets_widget_set_visible(hidden[i], 0);
        for (i = 0; i < sizeof(toolbar) / sizeof(toolbar[0]); ++i) button = caption_columns(ui, toolbar[i], button);
        if (button > SHELL_BUTTON + 4) button = SHELL_BUTTON + 4;
        caption = caption_columns(ui, ui->type_label, SHELL_CAPTION);
        if (caption > SHELL_CAPTION + 6) caption = SHELL_CAPTION + 6;
        password_caption = caption_columns(ui, ui->password_label, SHELL_PASSWORD_CAPTION);
        if (password_caption > SHELL_PASSWORD_CAPTION + 16) password_caption = SHELL_PASSWORD_CAPTION + 16;
        get_password = caption_columns(ui, ui->get_password, SHELL_GET_PASSWORD);
        if (get_password > SHELL_GET_PASSWORD + 12) get_password = SHELL_GET_PASSWORD + 12;
        for (i = 0; i < sizeof(toolbar) / sizeof(toolbar[0]); ++i) rect(toolbar[i], 1 + (int)i * (button + 1), 0, button, 3);
        {
#ifdef __APPLE__
            /* The two checkboxes stand side by side under the type. */
            int label_x = 2 + 5 * (button + 1), type_x = label_x + caption, check_x = type_x;
            int advanced = caption_columns(ui, ui->advanced, 11), force = caption_columns(ui, ui->force, 13);
            if (check_x + advanced + force + 2 > columns) check_x = label_x; /* Long captions start under the label. */
            if (check_x + advanced + force + 2 > columns) force = columns - check_x - advanced - 2;
            rect(ui->type_label, label_x, 1, caption, 1);
            rect(ui->file_type, type_x, 1, columns - type_x - 1 > 30 ? 30 : columns - type_x - 1, 1);
            rect(ui->advanced, check_x, 2, advanced, 1);
            rect(ui->force, check_x + advanced + 1, 2, force, 1);
#else
            int label_x = 2 + 5 * (button + 1), type_x = label_x + caption, advanced = caption_columns(ui, ui->advanced, SHELL_CHECK), type_width;
            if (advanced > SHELL_CHECK + 6) advanced = SHELL_CHECK + 6;
            type_width = columns - type_x - advanced - 2;
            if (type_width > 24) type_width = 24;
            rect(ui->type_label, label_x, 1, caption, 1);
            rect(ui->file_type, type_x, 1, type_width, 1);
            rect(ui->advanced, type_x + type_width + 1, 1, advanced, 1);
            rect(ui->force, label_x, 2, caption_columns(ui, ui->force, SHELL_CHECK + 2), 1);
#endif
        }
        rect(ui->password_label, 1, 3, password_caption, 1);
        rect(ui->password, 1 + password_caption, 3, columns - password_caption - get_password - 4, 1);
        rect(ui->get_password, columns - get_password - 1, 3, get_password, 1);
        log_rows = ui->log_visible ? 7 : 0;
        detail_rows = ui->advanced_visible ? (rows - log_rows - 10 < 6 ? rows - log_rows - 10 : 6) : 0;
        rect(ui->members, 0, 4, columns, rows - 5 - log_rows - detail_rows);
        xxwidgets_widget_set_visible(ui->details, ui->advanced_visible);
        if (ui->advanced_visible) rect(ui->details, 1, rows - 1 - detail_rows - log_rows, columns - 2, detail_rows);
        xxwidgets_widget_set_visible(ui->log_label, ui->log_visible);
        xxwidgets_widget_set_visible(ui->log, ui->log_visible);
        if (ui->log_visible) {
            rect(ui->log_label, 1, rows - 8, columns - 2, 1);
            rect(ui->log, 1, rows - 7, columns - 2, 6);
        }
        rect(ui->metadata, 1, rows - 1, columns - SHELL_STATUS - 3, 1);
        rect(ui->status, ui->busy ? 1 : columns - SHELL_STATUS - 1, rows - 1, ui->busy ? columns - SHELL_PROGRESS - 3 : SHELL_STATUS, 1);
        rect(ui->progress, columns - SHELL_PROGRESS - 1, rows - 1, SHELL_PROGRESS, 1);
        xxwidgets_widget_set_visible(ui->metadata, !ui->busy);
        xxwidgets_widget_set_visible(ui->progress, ui->busy);
#ifdef __APPLE__
        if (ui->layout_ready && ui->cell_height >= 1) add_spacing(ui, toolbar, sizeof(toolbar) / sizeof(toolbar[0]));
        xfu_native_shell_fit_columns(ui->shell, ui->members);
#endif
        return;
    }
#ifndef _WIN32
    /* Win32 browses with its common dialog; other desktops need a native chooser. */
    if (!xxwidgets_file_dialog_available(ui->app)) native_browse = 0;
#endif
    if (columns < CLASSIC_MIN_COLUMNS) columns = CLASSIC_MIN_COLUMNS;
    if (rows < (ui->backend == XXWIDGETS_BACKEND_NATIVE ? NATIVE_MIN_ROWS : CLASSIC_MIN_ROWS))
        rows = ui->backend == XXWIDGETS_BACKEND_NATIVE ? NATIVE_MIN_ROWS : CLASSIC_MIN_ROWS;
    ui->columns = columns;
    ui->rows = rows;
    browse_width = native_browse ? 11 : 0;
    rect(ui->archive_label, 1, 0, 9, 1);
    rect(ui->archive_path, 10, 0, columns - 11 - browse_width, 1);
    rect(ui->archive_browse, columns - 11, 0, 10, 1);
    xxwidgets_widget_set_visible(ui->archive_browse, native_browse);
    rect(ui->output_label, 1, 1, 9, 1);
    rect(ui->output_dir, 10, 1, columns - 40, 1);
    rect(ui->type_label, columns - 29, 1, 10, 1);
    rect(ui->file_type, columns - 19, 1, 18, 1);
    rect(ui->password_label, 1, 2, 21, 1);
    rect(ui->password, 22, 2, columns - 41, 1);
    rect(ui->get_password, columns - 17, 2, 16, 1);
    {
        /* From the left, and from the right edge. */
        xxwidgets_widget *const actions[] = {ui->open, ui->extract, ui->test, ui->cancel, ui->quit}, *const choices[] = {ui->formats_button, ui->about_button, ui->options, ui->advanced};
        static const int action_base[] = {11, 13, 10, 10, 10}, choice_base[] = {15, 10, 12, 16};
        int widths[5], force = caption_columns(ui, ui->force, 16), i, x = 1;
        if (force > 20) force = 20;
        row_columns(ui, actions, action_base, 5, columns - force - 3, widths);
        for (i = 0; i < 5; x += widths[i++] + 1) rect(actions[i], x, 3, widths[i], 1);
        rect(ui->force, columns - force - 1, 3, force, 1);
        row_columns(ui, choices, choice_base, 4, columns - 18, widths);
        for (i = 4, x = columns; i-- > 0;) {
            x -= widths[i] + 1;
            rect(choices[i], x, 5, widths[i], 1);
        }
        members_width = x - 2;
    }
    xxwidgets_widget_set_visible(ui->details, ui->advanced_visible);
    /* Rows 0-5 hold the fields, buttons and the members heading; the rest is
     * members, metadata, optional details, progress, status, log and help. */
    extra = rows > CLASSIC_MIN_ROWS ? rows - CLASSIC_MIN_ROWS : 0;
    log_height = 2 + extra / 4;
    details_height = ui->advanced_visible ? 3 : 0;
    gap = 1; /* Between the metadata (and details) and the progress bar. */
    archive_height = rows - 12 - log_height - details_height;
    /* The members browser is drawn no shorter than about 4.2 rows: a short
     * window gives up a details row, then the gap, before it gets less. A
     * scrolled list (details, log) is itself drawn about two rows tall. */
    if (ui->advanced_visible && archive_height < 5) {
        --details_height;
        ++archive_height;
    }
    if (ui->advanced_visible && archive_height < 5) {
        gap = 0;
        ++archive_height;
    }
    metadata_y = 6 + archive_height;
    progress_y = metadata_y + 1 + details_height + gap;
    rect(ui->members_label, 1, 5, members_width, 1);
    rect(ui->members, 1, 6, columns - 2, archive_height);
    rect(ui->metadata, 1, metadata_y, columns - 2, 1);
    if (ui->advanced_visible) rect(ui->details, 1, metadata_y + 1, columns - 2, details_height);
    rect(ui->progress, 1, progress_y, columns - 2, 1);
    rect(ui->status, 1, progress_y + 1, columns - 2, 1);
    rect(ui->log_label, 1, progress_y + 2, columns - 2, 1);
    rect(ui->log, 1, progress_y + 3, columns - 2, log_height);
    rect(ui->help, 1, rows - 1, columns - 2, 1);
}

static void resize_native(ui_state *ui)
{
#ifdef _WIN32
    RECT bounds;
    if (ui->layout_ready && ui->backend == XXWIDGETS_BACKEND_NATIVE && ui->cell_width && ui->cell_height &&
        GetClientRect((HWND)xxwidgets_widget_native_handle(ui->window), &bounds))
        layout(ui, (bounds.right - bounds.left) / ui->cell_width, (bounds.bottom - bounds.top) / ui->cell_height);
#elif defined(__APPLE__)
    /* Whole cells that fit: AppKit reports the nearest number, which can be
     * one more, and the last row would be cut. */
    int width, height;
    if (ui->layout_ready && ui->backend == XXWIDGETS_BACKEND_NATIVE && ui->cell_width >= 1 && ui->cell_height >= 1 &&
        xxwidgets_window_get_client_size(ui->window, &width, &height) == XXWIDGETS_OK) {
        int columns = (int)((width + 0.5) / ui->cell_width), rows = (int)((height + 0.5) / ui->cell_height);
        if (columns != ui->window_columns || rows != ui->window_rows) {
            ui->window_columns = columns;
            ui->window_rows = rows;
            layout(ui, columns, rows);
        }
    }
#else
    /* The backend has already converted the new window size to cells. */
    xxwidgets_rect bounds;
    if (ui->layout_ready && ui->backend == XXWIDGETS_BACKEND_NATIVE && xxwidgets_widget_get_rect(ui->window, &bounds) == XXWIDGETS_OK &&
        (bounds.width != ui->window_columns || bounds.height != ui->window_rows)) {
        ui->window_columns = bounds.width;
        ui->window_rows = bounds.height;
        layout(ui, bounds.width, bounds.height);
    }
#endif
}

static void resize_terminal(ui_state *ui)
{
    int columns = 80, rows = 25;
    xxwidgets_rect bounds;
    if (ui->backend != XXWIDGETS_BACKEND_TUI) return;
#ifdef _WIN32
    HANDLE output = CreateFileW(L"CONOUT$", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (output != INVALID_HANDLE_VALUE) {
        if (GetConsoleScreenBufferInfo(output, &info)) {
            columns = info.srWindow.Right - info.srWindow.Left + 1;
            rows = info.srWindow.Bottom - info.srWindow.Top + 1;
        }
        CloseHandle(output);
    }
#else
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col && size.ws_row) {
        columns = size.ws_col;
        rows = size.ws_row;
    }
#endif
    columns -= 2;
    rows -= 2;
    if (columns < CLASSIC_MIN_COLUMNS) columns = CLASSIC_MIN_COLUMNS;
    if (rows < CLASSIC_MIN_ROWS) rows = CLASSIC_MIN_ROWS;
    if (columns == ui->columns && rows == ui->rows) return;
    bounds.x = bounds.y = 0;
    bounds.width = columns;
    bounds.height = rows;
    xxwidgets_widget_set_rect(ui->window, bounds);
    layout(ui, columns, rows);
}

static int queue_password_retrieval(ui_state *ui)
{
    char *path;
    if (ui->job || ui->closing) return 0;
    path = widget_text(ui->archive_path);
    if (!path || !path[0]) {
        free(path);
        show_status(ui, XXTR("Open an archive first."));
        return 0;
    }
    free(path);
    ui->pending_password_retrieval = 1;
    ui->pending_command = XFU_COMMAND_LIST;
    return 1;
}

static void on_event(xxwidgets_app *app, const xxwidgets_event *event, void *user)
{
    ui_state *ui = (ui_state *)user;
    (void)app;
#ifndef _WIN32
    if (!ui->job && !ui->closing &&
        ((event->type == XXWIDGETS_EVENT_CLICK && (event->widget == ui->open || event->widget == ui->extract || event->widget == ui->test ||
                                                   event->widget == ui->archive_browse || event->widget == ui->get_password)) ||
         (event->type == XXWIDGETS_EVENT_ACTIVATE && event->widget == ui->archive_path) || (event->type == XXWIDGETS_EVENT_SELECT && event->widget == ui->file_type))) {
        /* Before the action reads them, so Browse, Unpack and the job all
         * see the same path. */
        expand_home_field(ui->archive_path);
        expand_home_field(ui->output_dir);
    }
#endif
    if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == ui->get_password) {
        ui->busy_focus = ui->get_password;
        queue_password_retrieval(ui);
    } else if (event->type == XXWIDGETS_EVENT_CHANGE && event->widget == ui->password) {
        password_edited(ui);
    } else if (event->type == XXWIDGETS_EVENT_CHANGE && event->widget == ui->archive_path && ui->password) {
        char *path = widget_text(ui->archive_path);
        if (!path || !password_archive_changed(ui, path)) show_status(ui, XXTR("Cannot reset the archive password."));
        free(path);
    } else if (event->type == XXWIDGETS_EVENT_SHORTCUT && event->widget == ui->window) {
#ifdef XFU_DESKTOP_SHELL
        if (desktop_shell(ui)) ui->pending_action = (xfu_shell_action)event->value;
#endif
#ifdef __APPLE__
    } else if (event->type == XXWIDGETS_EVENT_DROP_FILES && event->widget == ui->window) {
        size_t i;
        /* The first file opens here; each further one in a new window. */
        for (i = 0; i < event->path_count && i < 64; ++i) native_action(ui, i ? XFU_SHELL_OPEN_NEW_WINDOW : XFU_SHELL_OPEN_PATH, event->paths[i]);
#endif
    } else if (event->widget == ui->file_type && event->type == XXWIDGETS_EVENT_SELECT && !ui->job && !ui->closing) {
        xx_var value = {0};
        ui->busy_focus = ui->file_type;
        if (xxwidgets_combobox_get_current(ui->file_type, &value) == XXWIDGETS_OK && value.type == XX_VAR_TYPE_UINT32) {
            char *path = widget_text(ui->archive_path);
            if (!path) {
                show_status(ui, XXTR("Cannot read the file path."));
                return;
            }
            free(ui->pending_type_path);
            ui->pending_type_path = path;
            {
                int idx = -1;
                if (xxwidgets_widget_get_value(ui->file_type, &idx) == XXWIDGETS_OK && idx >= 0 && (size_t)idx < ui->file_type_count && ui->offered_types) {
                    ui->selected_type = ui->offered_types[idx];
                } else if (ui->offered_types) {
                    size_t k;
                    ui->selected_type = (xx_unpack_handle_t){(xx_file_type_t)value.val.u32, XX_UNPACK_CARRIER_NONE};
                    for (k = 0; k < ui->file_type_count; ++k) {
                        if (ui->offered_types[k].type == (xx_file_type_t)value.val.u32) {
                            ui->selected_type = ui->offered_types[k];
                            break;
                        }
                    }
                } else {
                    ui->selected_type = (xx_unpack_handle_t){(xx_file_type_t)value.val.u32, XX_UNPACK_CARRIER_NONE};
                }
            }
            ui->type_chosen = 1;
            if (!clear_members(ui)) show_status(ui, XXTR("Cannot clear the previous archive listing."));
            ui->pending_extract_selected = 0;
            ui->pending_command = XFU_COMMAND_LIST;
        }
    } else if (event->type == XXWIDGETS_EVENT_CLOSE || (event->type == XXWIDGETS_EVENT_CLICK && event->widget == ui->quit)) {
        ui->closing = 1;
        if (ui->job) cancel_job(ui);
        else ui->running = 0;
    } else if (event->widget == ui->advanced && (event->type == XXWIDGETS_EVENT_CHANGE || event->type == XXWIDGETS_EVENT_CLICK)) {
        int checked = 0;
        if (xxwidgets_widget_get_value(ui->advanced, &checked) != XXWIDGETS_OK) return;
        change_advanced(ui, checked);
    } else if (event->widget == ui->force && (event->type == XXWIDGETS_EVENT_CHANGE || event->type == XXWIDGETS_EVENT_CLICK)) {
        int checked = 0;
        if (xxwidgets_widget_get_value(ui->force, &checked) != XXWIDGETS_OK) return;
        change_force(ui, checked);
    } else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == ui->options) {
        ui->options_requested = 1;
    } else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == ui->about_button) {
        ui->about_requested = 1;
    } else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == ui->formats_button) {
        ui->formats_requested = 1;
    } else if (event->type == XXWIDGETS_EVENT_RESIZE && event->widget == ui->window) {
        resize_native(ui);
    } else if ((event->type == XXWIDGETS_EVENT_SELECT || event->type == XXWIDGETS_EVENT_CHANGE) && event->widget == ui->members) {
        update_metadata(ui);
    } else if (event->type == XXWIDGETS_EVENT_ACTIVATE && event->widget == ui->archive_path) {
        if (!ui->job && !ui->closing) {
            ui->pending_command = XFU_COMMAND_LIST;
            ui->busy_focus = ui->archive_path;
        }
    } else if (event->type == XXWIDGETS_EVENT_ACTIVATE && event->widget == ui->members) {
#ifdef XFU_DESKTOP_SHELL
        if (desktop_shell(ui)) ui->pending_action = XFU_SHELL_INFO;
#endif
    } else if (event->type == XXWIDGETS_EVENT_CONTEXT_MENU && event->widget == ui->members) {
#ifdef XFU_DESKTOP_SHELL
        if (desktop_shell(ui) && !ui->closing) {
            ui->context_x = event->x;
            ui->context_y = event->y;
            ui->context_pending = 1;
        }
#endif
    } else if (event->type == XXWIDGETS_EVENT_CLICK) {
#ifdef XFU_DESKTOP_SHELL
        if (desktop_shell(ui)) {
            if (event->widget == ui->open) ui->pending_action = XFU_SHELL_OPEN;
            else if (event->widget == ui->extract) ui->pending_action = XFU_SHELL_EXTRACT;
            else if (event->widget == ui->test) ui->pending_action = XFU_SHELL_TEST;
            else if (event->widget == ui->copy_path) ui->pending_action = XFU_SHELL_COPY;
            else if (event->widget == ui->info) ui->pending_action = XFU_SHELL_INFO;
            else if (event->widget == ui->log_toggle) ui->pending_action = XFU_SHELL_LOG;
            else if (event->widget == ui->cancel) ui->pending_action = XFU_SHELL_CANCEL;
            return;
        }
#endif
        if (event->widget == ui->cancel) cancel_job(ui);
        else if (!ui->job && !ui->closing) {
            if (event->widget == ui->open) ui->pending_command = XFU_COMMAND_LIST;
            else if (event->widget == ui->extract) {
                if (!xxwidgets_settings_get_bool(ui->settings, UI_SETTING_EXTRACT_BESIDE, 1) || set_beside_output(ui)) ui->pending_command = XFU_COMMAND_EXTRACT;
            }
            else if (event->widget == ui->test) ui->pending_command = XFU_COMMAND_TEST;
            else if (event->widget == ui->archive_browse) ui->browse_requested = 1;
            if (event->widget == ui->open || event->widget == ui->extract || event->widget == ui->test || event->widget == ui->archive_browse)
                ui->busy_focus = event->widget;
        }
    }
}

static int select_source_member(ui_state *ui, size_t source)
{
    size_t row;
    if (source >= ui->listed_count || !ui->listed_entries[source].name) return 0;
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        const char *name = ui->listed_entries[source].name;
        size_t end = strlen(name), parent = 0, i, count;
        char *directory;
        xxwidgets_status status;
        /* Ignore a directory record's trailing slash when finding its parent.
         * Select by original source index so synthesized folders never stand
         * in for a real member's password metadata. */
        while (end && (name[end - 1] == '/' || name[end - 1] == '\\')) --end;
        for (i = 0; i < end; ++i)
            if (name[i] == '/' || name[i] == '\\') parent = i + 1;
        directory = (char *)malloc(parent + 1);
        if (!directory) return 0;
        memcpy(directory, name, parent);
        directory[parent] = 0;
        status = xxwidgets_archivebrowser_set_directory(ui->members, directory);
        free(directory);
        if (status != XXWIDGETS_OK) return 0;
        count = xxwidgets_archivebrowser_visible_count(ui->members);
        for (row = 0; row < count; ++row) {
            xxwidgets_archive_browser_entry entry;
            size_t index;
            if (xxwidgets_archivebrowser_get_entry(ui->members, row, &index, &entry) != XXWIDGETS_OK) return 0;
            if (browser_listed(ui, index) == source) break;
        }
        if (row == count) return 0;
    } else row = source;
    if (row > INT_MAX || xxwidgets_widget_set_value(ui->members, (int)row) != XXWIDGETS_OK) return 0;
    update_metadata(ui);
    return 1;
}

static int finish_password_retrieval(ui_state *ui, const ui_job *job)
{
    size_t source = job->retrieve_member;
    int manual = ui->password_manual;
    if (source == SIZE_MAX) {
        for (source = 0; source < ui->listed_count; ++source)
            if (ui->listed_entries[source].embedded_password) break;
    } else if (source >= ui->listed_count || !job->retrieve_member_name || strcmp(job->retrieve_member_name, ui->listed_entries[source].name)) {
        show_status(ui, XXTR("Selected member changed; existing password input kept."));
        return 1;
    }
    if (source < ui->listed_count && !select_source_member(ui, source)) {
        show_status(ui, XXTR("Cannot restore the selected member; existing password input kept."));
        return 2;
    }
    if (source >= ui->listed_count || !ui->listed_entries[source].embedded_password) {
        show_status(ui, job->retrieve_member == SIZE_MAX ? XXTR("No embedded password is available; existing input kept.")
                                                         : XXTR("The selected member has no embedded password; existing input kept."));
        return 1;
    }
    ui->password_manual = 0;
    if (!set_automatic_password(ui, ui->listed_entries[source].embedded_password)) {
        ui->password_manual = manual;
        show_status(ui, XXTR("Cannot display the recovered password; existing input kept."));
        return 2;
    }
    show_status(ui, XXTR("Password retrieved; automatic member recovery restored."));
    return 0;
}

static void smoke_retrieval_finished(ui_state *ui, const ui_job *job, int result)
{
    char *value = NULL;
    int okay = password_snapshot(ui, &value);
    if (result == 0) {
        char *display, *field, *caption;
        int escaped = 0;
        okay = okay && !ui->password_manual && ui->automatic_password && value && !strcmp(value, ui->automatic_password) && !job->request.password;
        if (job->retrieve_member != SIZE_MAX)
            okay = okay && job->retrieve_member < ui->listed_count && ui->listed_entries[job->retrieve_member].embedded_password &&
                   !strcmp(value, ui->listed_entries[job->retrieve_member].embedded_password);
        display = password_display(value ? value : "", &escaped);
        field = widget_text(ui->password);
        caption = widget_text(ui->password_label);
        okay = okay && display && field && caption && !strcmp(display, field) && !strcmp(caption, escaped ? XXTR("Password (escaped):") : XXTR("Password:"));
        free_password(display);
        free_password(field);
        free(caption);
    } else {
        const char *expected = ui->password_smoke_stage ? "UI retrieve manual override ; \\x0A" : ui->password_smoke_expected;
        okay = okay && ((value == NULL) == (expected == NULL)) && (!value || !strcmp(value, expected)) && (expected == NULL || ui->password_manual);
    }
    free_password(value);
    if (ui->password_smoke_stage == 3 || ui->password_smoke_stage == 4) {
        /* The actual worker is deliberately invalidated/cancelled before
         * drain_job can consume it. Its result must not replace manual input. */
        if (!okay || result != 2 || (ui->password_smoke_stage == 4 && !job->cancel_requested)) {
            ui->exit_code = 2;
            ui->running = 0;
            return;
        }
        ui->password_smoke_stage = ui->password_smoke_stage == 3 ? 4 : 6;
        ui->retrieve_smoke_click = 1;
        return;
    }
    if (!okay || result == 2) {
        ui->exit_code = job->result ? job->result : 2;
        ui->running = 0;
        return;
    }
    if (result == 1 && !ui->password_smoke_stage) {
        ui->exit_code = 1;
        ui->running = 0;
        return;
    }
    if (ui->password_smoke_stage == 6) {
        if (result != 0) {
            ui->exit_code = 2;
            ui->running = 0;
            return;
        }
        ui->password_smoke_stage = 2;
        ui->pending_command = XFU_COMMAND_TEST;
        return;
    }
    /* Retrieve one representative of each exact recovered group and one
     * member with no credential. This keeps real-corpus smoke runs bounded
     * without repeatedly reparsing hundreds of members from the same group. */
    while (ui->password_smoke_stage != 5 && ui->retrieve_smoke_member < ui->listed_count) {
        size_t source = ui->retrieve_smoke_member++, previous;
        const char *raw = ui->listed_entries[source].embedded_password;
        for (previous = 0; previous < source; ++previous) {
            const char *other = ui->listed_entries[previous].embedded_password;
            if ((!raw && !other) || (raw && other && !strcmp(raw, other))) break;
        }
        if (previous != source) continue;
        if (!select_source_member(ui, source) || xxwidgets_widget_set_text(ui->password, "UI retrieve manual override ; \\x0A") != XXWIDGETS_OK) {
            ui->exit_code = 2;
            ui->running = 0;
            return;
        }
        password_edited(ui);
        ui->password_smoke_stage = 1;
        /* Dispatch the real button event once drain_job releases its worker. */
        ui->retrieve_smoke_click = 1;
        return;
    }
    if (result != 0) {
        /* The last checked member may have no credential. Pick a verified
         * group explicitly before the final no-output test operation. */
        size_t source;
        for (source = 0; source < ui->listed_count; ++source)
            if (ui->listed_entries[source].embedded_password) break;
        if (source == ui->listed_count) {
            ui->exit_code = 2;
            ui->running = 0;
            return;
        }
        if (!select_source_member(ui, source)) {
            ui->exit_code = 2;
            ui->running = 0;
            return;
        }
        ui->password_smoke_stage = 5;
        ui->retrieve_smoke_click = 1;
        return;
    }
    if (xxwidgets_widget_set_text(ui->password, "UI retrieve manual override ; \\x0A") != XXWIDGETS_OK) {
        ui->exit_code = 2;
        ui->running = 0;
        return;
    }
    password_edited(ui);
    ui->password_smoke_stage = 3;
    ui->retrieve_smoke_click = 1;
}

/* Staged tests drive the real editor and ordinary list/test/extract job paths.
 * No password bytes are written to diagnostic logs. */
static int smoke_password_listing(ui_state *ui)
{
    size_t i;
    char *value = NULL;
    int have_password = 0;
    if (!ui->password || xxwidgets_widget_kind(ui->password) != XXWIDGETS_EDIT) return 0;
    if (ui->password_smoke == 2) {
        for (i = 0; i < ui->listed_count; ++i)
            if (ui->listed_entries[i].embedded_password) return 0;
        if (!password_snapshot(ui, &value)) return 0;
        i = (value == NULL) == (ui->password_smoke_expected == NULL) && (!value || !strcmp(value, ui->password_smoke_expected));
        free_password(value);
        return i != 0;
    }
    /* The normal listing replacement must reset navigation to archive root,
     * even when the preceding pass selected a nested member. */
    if (ui->password_smoke_stage == 1 && xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER && xxwidgets_archivebrowser_directory(ui->members)[0]) return 0;
    for (i = 0; i < ui->listed_count; ++i)
        if (ui->listed_entries[i].embedded_password) have_password = 1;
    for (i = 0; i < ui->listed_count; ++i) {
        const char *raw = ui->listed_entries[i].embedded_password;
        char *display, *field;
        int escaped, same;
        if (!select_source_member(ui, i) || !password_snapshot(ui, &value)) return 0;
        if (!raw) {
            /* Clear members/directories may coexist with protected payloads.
             * They have no replacement credential; retain the current auto
             * value. An entirely clear archive must have no auto value. */
            if ((!have_password && value) || (value && (!ui->automatic_password || strcmp(value, ui->automatic_password)))) {
                free_password(value);
                return 0;
            }
            free_password(value);
            value = NULL;
            continue;
        }
        display = password_display(raw, &escaped);
        field = widget_text(ui->password);
        same = value && display && field && !strcmp(value, raw) && !strcmp(field, display);
        free_password(value);
        value = NULL;
        free_password(display);
        free_password(field);
        if (!same) return 0;
    }
    if (ui->password_smoke_stage == 0) {
        const char *manual = "UI manual override ; \\x0A";
        char *archive = widget_text(ui->archive_path);
        xxwidgets_event edit = {.type = XXWIDGETS_EVENT_CHANGE, .widget = ui->password};
        xxwidgets_event change = {.type = XXWIDGETS_EVENT_CHANGE, .widget = ui->archive_path};
        int okay = 1;
        if (!archive || xxwidgets_widget_set_text(ui->password, manual) != XXWIDGETS_OK) {
            free(archive);
            return 0;
        }
        on_event(ui->app, &edit, ui);
        for (i = 0; i < ui->listed_count; ++i) {
            if (!select_source_member(ui, i) || !password_snapshot(ui, &value)) {
                okay = 0;
                break;
            }
            if (!value || strcmp(value, manual)) okay = 0;
            free_password(value);
            value = NULL;
            if (!okay) break;
        }
        /* Return from the explicit manual-edit test to automatic mode before
         * switching sources. This is test setup, not a user-facing reset flow. */
        ui->password_manual = 0;
        if (!set_automatic_password(ui, ui->listed_count ? ui->listed_entries[0].embedded_password : NULL) ||
            xxwidgets_widget_set_text(ui->archive_path, "password-smoke-other.zip") != XXWIDGETS_OK)
            okay = 0;
        on_event(ui->app, &change, ui);
        if (!password_snapshot(ui, &value) || value || ui->automatic_password || ui->password_listed_archive) okay = 0;
        free_password(value);
        value = NULL;
        if (xxwidgets_widget_set_text(ui->archive_path, archive) != XXWIDGETS_OK) okay = 0;
        on_event(ui->app, &change, ui);
        if (!password_snapshot(ui, &value) || value) okay = 0;
        free_password(value);
        free(archive);
        return okay;
    }
    return 1;
}

static xxwidgets_widget *create(ui_state *ui, xxwidgets_kind kind, const char *text)
{
    xxwidgets_widget *widget = NULL;
    xxwidgets_rect initial = {1, 1, 10, 1};
    if (xxwidgets_widget_create(ui->app, ui->window, kind, text, initial, &widget) != XXWIDGETS_OK) return NULL;
    return widget;
}

static int create_ui(ui_state *ui, const char *archive, const char *output)
{
    xxwidgets_rect bounds = {0, 0, 78, 23};
    xxwidgets_config config = {ui->backend, on_event, ui};
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) {
        bounds.x = bounds.y = 3;
        bounds.width = 112;
        bounds.height = 37;
        if (desktop_shell(ui)) {
#ifdef __APPLE__
            bounds.width = 96;
#else
            bounds.width = 160;
#endif
            bounds.height = 36;
        }
    }
    if (xxwidgets_app_create(&config, &ui->app) != XXWIDGETS_OK) return 0;
    if (!open_translation(ui)) return 0;
    load_fonts(ui);
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) {
        if (!apply_fonts(ui)) (void)xxwidgets_font_options_init(&ui->fonts);
        if (desktop_shell(ui) && xxwidgets_settings_get_bool(ui->settings, UI_SETTING_KEEP_SIZE, 0)) {
            /* The backend keeps the window inside the screen. */
            char size[32];
            int width, height;
            if (setting_text(ui, UI_SETTING_WINDOW_SIZE, size, sizeof(size)) && sscanf(size, "%4d,%4d", &width, &height) == 2 && width >= SHELL_MIN_COLUMNS && width <= 1000 &&
                height >= NATIVE_MIN_ROWS && height <= 500) {
                bounds.width = width;
                bounds.height = height;
            }
        }
    }
    if (xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, "XFileUnpacker", bounds, &ui->window) != XXWIDGETS_OK) return 0;
#ifndef _WIN32
    /* The classic layout follows RESIZE, so the window may shrink to its
     * minimum. Should the backend refuse, the window only loses that limit. */
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) (void)xxwidgets_window_set_minimum_size(ui->window, desktop_shell(ui) ? SHELL_MIN_COLUMNS : CLASSIC_MIN_COLUMNS, NATIVE_MIN_ROWS);
#endif
    if (!create_about(ui)) return 0;
    if (ui->smoke) xxwidgets_widget_set_visible(ui->window, 0);
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) xfu_set_application_icon(ui->window);
#define CONTROL(field, kind, text)          \
    do {                                    \
        ui->field = create(ui, kind, text); \
        if (!ui->field) return 0;           \
    } while (0)
    CONTROL(archive_label, XXWIDGETS_LABEL, XXTR("Archive:"));
    CONTROL(archive_path, XXWIDGETS_EDIT, archive);
    CONTROL(archive_browse, XXWIDGETS_BUTTON, XXTR("Browse..."));
    /* Created in on-screen order, which is also the Tab order. */
    CONTROL(output_label, XXWIDGETS_LABEL, XXTR("Output:"));
    CONTROL(output_dir, XXWIDGETS_EDIT, output);
    CONTROL(type_label, XXWIDGETS_LABEL, XXTR("Unpack:"));
    CONTROL(file_type, XXWIDGETS_COMBOBOX, XXTR("Automatic"));
    CONTROL(password_label, XXWIDGETS_LABEL, XXTR("Password:"));
    CONTROL(password, XXWIDGETS_EDIT, "");
    CONTROL(get_password, XXWIDGETS_BUTTON, XXTR("Get password"));
    CONTROL(open, XXWIDGETS_BUTTON, desktop_shell(ui) ? XXTR("Open") : XXTR("Open (l)"));
    CONTROL(extract, XXWIDGETS_BUTTON, desktop_shell(ui) ? XXTR("Extract") : XXTR("Extract (x)"));
    CONTROL(test, XXWIDGETS_BUTTON, desktop_shell(ui) ? XXTR("Test") : XXTR("Test (t)"));
    CONTROL(cancel, XXWIDGETS_BUTTON, XXTR("Cancel"));
    CONTROL(quit, XXWIDGETS_BUTTON, XXTR("Quit"));
    CONTROL(members_label, XXWIDGETS_LABEL, XXTR("Archive members"));
    CONTROL(formats_button, XXWIDGETS_BUTTON, XXTR("File types..."));
    CONTROL(about_button, XXWIDGETS_BUTTON, XXTR("About..."));
    CONTROL(options, XXWIDGETS_BUTTON, XXTR("Options..."));
    CONTROL(advanced, XXWIDGETS_CHECKBOX, XXTR("Advanced"));
    CONTROL(force, XXWIDGETS_CHECKBOX, XXTR("Force"));
    CONTROL(members, ui->backend == XXWIDGETS_BACKEND_NATIVE ? XXWIDGETS_ARCHIVEBROWSER : XXWIDGETS_ARCHIVEVIEW, "");
    CONTROL(metadata, XXWIDGETS_LABEL, XXTR("No member selected."));
    CONTROL(details, XXWIDGETS_LISTBOX, "");
    CONTROL(progress, XXWIDGETS_PROGRESS, "");
    CONTROL(status, XXWIDGETS_LABEL, XXTR("Ready. Enter an archive path and select Open (l)."));
    CONTROL(log_label, XXWIDGETS_LABEL, XXTR("Operation log"));
    CONTROL(log, XXWIDGETS_LISTBOX, "");
    /* Escape quits only the terminal edition; a desktop window closes normally. */
    CONTROL(help, XXWIDGETS_LABEL,
            ui->backend == XXWIDGETS_BACKEND_NATIVE ? XXTR("Tab: next control | Enter: activate | Arrows: select")
                                                    : XXTR("Tab: next control | Enter: activate | Arrows: select | Esc: quit"));
    if (desktop_shell(ui)) {
        CONTROL(copy_path, XXWIDGETS_BUTTON, XXTR("Copy path"));
        CONTROL(info, XXWIDGETS_BUTTON, XXTR("Info"));
        CONTROL(log_toggle, XXWIDGETS_BUTTON, XXTR("Log"));
        {
            char *shown = display_text(archive);
            xxwidgets_archivebrowser_set_archive(ui->members, shown ? shown : "");
            free(shown);
        }
        xxwidgets_widget_set_text(ui->status, XXTR("Open an archive or drop it here."));
        xxwidgets_widget_set_text(ui->metadata, "");
#ifdef __APPLE__
        xxwidgets_widget_set_text(ui->type_label, XXTR("Open as:"));
        xxwidgets_widget_set_text(ui->advanced, XXTR("Show all details"));
        xxwidgets_widget_set_text(ui->force, XXTR("Keep damaged files"));
        xxwidgets_widget_set_text(ui->get_password, XXTR("Find password"));
#endif
        {
            /* Help on hover; a system without it only loses the help. */
            const struct {
                xxwidgets_widget *widget;
                const char *text;
            } tips[] = {{ui->open, XXTR("Choose an archive to open")},
                        {ui->extract, XXTR("Extract everything in this archive")},
                        {ui->test, XXTR("Check that every file can be read, without extracting")},
                        {ui->copy_path, XXTR("Copy the path of the selected file inside the archive")},
                        {ui->info, XXTR("Show what is known about the selected file or the archive")},
                        {ui->file_type, XXTR("How to read this file. Automatic suits most archives.")},
                        {ui->advanced, XXTR("Show every property stored for each file")},
                        {ui->force, XXTR("When a file is damaged, save the part that can be read")},
                        {ui->password, XXTR("Needed only for encrypted archives")},
                        {ui->get_password, XXTR("Look for a password stored in the archive itself")}};
            size_t i;
            for (i = 0; i < sizeof(tips) / sizeof(tips[0]); ++i) (void)xxwidgets_widget_set_tooltip(tips[i].widget, tips[i].text);
        }
    }
#undef CONTROL
    {
        ui_job initial = {0};
        initial.archive_path = "";
        initial.selected_type = (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        if (!populate_file_types(ui, &initial)) return 0;
    }
    if (xxwidgets_widget_set_value(ui->advanced, ui->advanced_visible) != XXWIDGETS_OK) return 0;
    if (xxwidgets_widget_set_value(ui->force, ui->force_enabled) != XXWIDGETS_OK) return 0;
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER && xxwidgets_archivebrowser_set_advanced(ui->members, ui->advanced_visible) != XXWIDGETS_OK)
        return 0;
    layout(ui, bounds.width, bounds.height);
    ui->window_columns = bounds.width;
    ui->window_rows = bounds.height;
    measure_cells(ui);
    ui->layout_ready = 1;
#ifdef XFU_DESKTOP_SHELL
    if (desktop_shell(ui)) {
        xfu_shell_button buttons[] = {
            {ui->open, XFU_SHELL_OPEN}, {ui->extract, XFU_SHELL_EXTRACT}, {ui->test, XFU_SHELL_TEST}, {ui->copy_path, XFU_SHELL_COPY}, {ui->info, XFU_SHELL_INFO}};
        if (!xfu_native_shell_attach(ui->window, buttons, sizeof(buttons) / sizeof(buttons[0]), native_action, ui, &ui->shell)) return 0;
#ifdef __APPLE__
        if (!ui->smoke) {
            char path[PATH_MAX];
            if (xxwidgets_recent_files_default_path("XFileUnpacker", path, sizeof(path)) == XXWIDGETS_OK) ui->recent_path = copy_text(path);
        }
        if (!open_recent(ui)) return 0;
#endif
        resize_native(ui);
    }
#endif
    apply_window_options(ui);
    set_busy(ui, 0);
    if (!ui->smoke) xxwidgets_widget_focus(desktop_shell(ui) ? ui->members : ui->archive_path);
    return 1;
}

static void report(xxwidgets_backend backend, const char *message, int error)
{
#ifdef _WIN32
    if (backend == XXWIDGETS_BACKEND_NATIVE) {
        int length = MultiByteToWideChar(CP_UTF8, 0, message, -1, NULL, 0);
        wchar_t *wide = (wchar_t *)malloc((size_t)length * sizeof(*wide));
        if (wide) {
            MultiByteToWideChar(CP_UTF8, 0, message, -1, wide, length);
            MessageBoxW(NULL, wide, L"XFileUnpacker", MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
            free(wide);
        }
        return;
    }
#else
    (void)backend;
#endif
    fprintf(error ? stderr : stdout, "%s\n", message);
}

static const char ui_usage[] =
    "XFileUnpacker -- unpack archives with xxfclib\n\n"
    "Usage: XFileUnpacker|xfut [<command>] [<archive>] [arguments]\n\n"
    "Commands (7-Zip letters):\n"
    "  x <archive> [-o<dir>]     Extract with full paths\n"
    "  l <archive>               List contents\n"
    "  t <archive>               Test archive contents in memory\n\n"
    "Without a command, an archive path opens its listing.\n"
    "On Windows, XFileUnpacker opens further archive paths (files dropped on its icon) in new windows.\n"
    "-o<dir>: output directory for x (default: the current directory).\n"
    "--handle <name|id>: select an unpack handle in the Unpack list (default: Automatic).\n"
    "Names and XX_FILE_TYPE_* names are case-insensitive; IDs use the file-type enum.\n"
    "-p<password>: initialize the editable Password field (-p for an empty password).\n"
    "Recovered passwords autofill unless edited; manual input is literal.\n"
    "Automatic values allow per-member recovery; explicit input overrides it.\n"
    "Password (escaped) displays controls/byte escapes while keeping the original credential.\n"
    "Opens existing archives only; create archives with: xfu a <archive> <file>...\n"
    "--translation <file.po>: interface language from a catalog (also XFU_TRANSLATION).\n"
    "--help: show help. --smoke-test: hidden widget/backend lifecycle check.\n"
    "Tab navigates controls; Enter activates buttons; arrows select members.\n"
    "Cancel requests a safe stop, including while decoding a member.";

#ifdef _WIN32
typedef struct smoke_console {
    HANDLE input, output, inherited_input, inherited_output;
    int allocated;
} smoke_console;

static int smoke_console_create(smoke_console *console)
{
    console->input = console->output = INVALID_HANDLE_VALUE;
    console->inherited_input = GetStdHandle(STD_INPUT_HANDLE);
    console->inherited_output = GetStdHandle(STD_OUTPUT_HANDLE);
    /* An explicitly requested test owns a private, hidden terminal. */
    if (!AllocConsole()) {
        if (GetLastError() != ERROR_ACCESS_DENIED || !FreeConsole() || !AllocConsole()) return 0;
    }
    console->allocated = 1;
    if (GetConsoleWindow()) ShowWindow(GetConsoleWindow(), SW_HIDE);
    console->input = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    console->output = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (console->input == INVALID_HANDLE_VALUE || console->output == INVALID_HANDLE_VALUE) return 0;
    return SetStdHandle(STD_INPUT_HANDLE, console->input) && SetStdHandle(STD_OUTPUT_HANDLE, console->output) && FlushConsoleInputBuffer(console->input);
}

static void smoke_console_destroy(smoke_console *console)
{
    if (console->input != INVALID_HANDLE_VALUE) CloseHandle(console->input);
    if (console->output != INVALID_HANDLE_VALUE) CloseHandle(console->output);
    if (console->allocated) FreeConsole();
    SetStdHandle(STD_INPUT_HANDLE, console->inherited_input);
    SetStdHandle(STD_OUTPUT_HANDLE, console->inherited_output);
}
#endif

#ifdef _WIN32
typedef struct about_smoke_state {
    HWND owner;
    xxwidgets_app *app;
    int ticks, valid;
} about_smoke_state;

static BOOL CALLBACK smoke_find_about(HWND window, LPARAM result)
{
    wchar_t title[80];
    GetWindowTextW(window, title, 80);
    if (!wcscmp(title, L"About XFileUnpacker")) {
        *(HWND *)result = window;
        return FALSE;
    }
    return TRUE;
}

static VOID CALLBACK smoke_close_about(HWND unused, UINT message, UINT_PTR timer, DWORD time)
{
    about_smoke_state *state = (about_smoke_state *)timer;
    HWND dialog = NULL;
    wchar_t body[2048];
    (void)unused;
    (void)message;
    (void)time;
    EnumThreadWindows(GetCurrentThreadId(), smoke_find_about, (LPARAM)&dialog);
    if (!dialog) {
        if (++state->ticks >= 100) {
            KillTimer(state->owner, timer);
            xxwidgets_app_quit(state->app, 2);
        }
        return;
    }
    state->valid = !IsWindowEnabled(state->owner) && GetWindow(dialog, GW_OWNER) == state->owner && GetWindowTextW(GetDlgItem(dialog, 101), body, 2048) &&
                   wcsstr(body, L"XFileUnpacker") && wcsstr(body, L"Version ") && wcsstr(body, L"MIT License") && GetDlgItem(dialog, 102) &&
                   SendMessageW(dialog, WM_GETICON, ICON_BIG, 0);
    KillTimer(state->owner, timer);
    PostMessageW(dialog, WM_CLOSE, 0, 0);
}

static BOOL CALLBACK smoke_find_formats(HWND window, LPARAM result)
{
    wchar_t title[80];
    GetWindowTextW(window, title, 80);
    if (!wcscmp(title, L"Supported file types")) {
        *(HWND *)result = window;
        return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK smoke_find_copy_button(HWND window, LPARAM result)
{
    wchar_t text[40];
    GetWindowTextW(window, text, 40);
    if (!wcscmp(text, L"Copy all")) {
        *(HWND *)result = window;
        return FALSE;
    }
    return TRUE;
}

static VOID CALLBACK smoke_close_formats(HWND unused, UINT message, UINT_PTR timer, DWORD time)
{
    about_smoke_state *state = (about_smoke_state *)timer;
    HWND dialog = NULL, copy = NULL, edit;
    wchar_t *body;
    int length;
    size_t lines = 0, count = 0, expected_lines = 0;
    char *expected;
    (void)unused;
    (void)message;
    (void)time;
    EnumThreadWindows(GetCurrentThreadId(), smoke_find_formats, (LPARAM)&dialog);
    if (!dialog) {
        if (++state->ticks >= 100) {
            KillTimer(state->owner, timer);
            xxwidgets_app_quit(state->app, 2);
        }
        return;
    }
    edit = GetDlgItem(dialog, 101);
    length = GetWindowTextLengthW(edit);
    body = length > 0 ? (wchar_t *)calloc((size_t)length + 1, sizeof(*body)) : NULL;
    expected = ui_supported_types_text(&count);
    EnumChildWindows(dialog, smoke_find_copy_button, (LPARAM)&copy);
    if (body && expected && GetWindowTextW(edit, body, length + 1)) {
        wchar_t *cursor;
        const char *expected_cursor;
        for (cursor = body; *cursor; ++cursor)
            if (*cursor == L'\n') ++lines;
        for (expected_cursor = expected; *expected_cursor; ++expected_cursor)
            if (*expected_cursor == '\n') ++expected_lines;
        state->valid = !IsWindowEnabled(state->owner) && GetWindow(dialog, GW_OWNER) == state->owner && copy && IsWindowEnabled(copy) &&
                       (GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY) && wcsstr(body, L"Supported file types (xxfclib): ") && wcsstr(body, L"CPX4") &&
                       wcsstr(body, L"TAR.GZ") && wcsstr(body, L"Xamarin compressed assembly (XALZ)") && count > 1200 &&
                       wcsstr(body, L"Archive creation: 7z, ZIP, TAR, GZIP, BZIP2, XZ, WIM (stored, XPRESS, LZX, LZMS)") && lines == expected_lines;
    }
    free(body);
    free(expected);
    KillTimer(state->owner, timer);
    PostMessageW(dialog, WM_CLOSE, 0, 0);
}

typedef struct encryption_smoke_ack {
    HWND owner;
    DWORD ui_thread;
    int native, seen, valid, ticks, active;
} encryption_smoke_ack;

static BOOL CALLBACK smoke_find_encryption(HWND window, LPARAM data)
{
    wchar_t title[80];
    GetWindowTextW(window, title, 80);
    if (!wcscmp(title, L"Encrypted archive")) {
        *(HWND *)data = window;
        return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK smoke_encryption_text(HWND window, LPARAM data)
{
    wchar_t text[1024];
    GetWindowTextW(window, text, 1024);
    if (wcsstr(text, L"password") && (wcsstr(text, L"encrypted") || wcsstr(text, L"unlock"))) *(int *)data = 1;
    return TRUE;
}

static VOID CALLBACK smoke_ack_encryption_native(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    encryption_smoke_ack *ack = (encryption_smoke_ack *)timer;
    HWND dialog = NULL;
    int text = 0;
    (void)window;
    (void)message;
    (void)time;
    if (!ack->active) return;
    EnumThreadWindows(ack->ui_thread, smoke_find_encryption, (LPARAM)&dialog);
    if (!dialog) {
        if (++ack->ticks >= 300) {
            encryption_smoke_trace("native notice not found");
            KillTimer(ack->owner, timer);
            ack->active = 0;
        }
        return;
    }
    EnumChildWindows(dialog, smoke_encryption_text, (LPARAM)&text);
    ack->seen = 1;
    ack->valid = text && !IsWindowEnabled(ack->owner) && GetWindow(dialog, GW_OWNER) == ack->owner;
    encryption_smoke_trace("native notice seen body=%d modal=%d owner=%d", text, !IsWindowEnabled(ack->owner), GetWindow(dialog, GW_OWNER) == ack->owner);
    KillTimer(ack->owner, timer);
    ack->active = 0;
    PostMessageW(dialog, WM_COMMAND, IDOK, 0);
}

static DWORD WINAPI smoke_ack_encryption(LPVOID data)
{
    encryption_smoke_ack *ack = (encryption_smoke_ack *)data;
    unsigned ticks;
    for (ticks = 0; ticks < 300; ++ticks) {
        {
            HANDLE output = CreateFileW(L"CONOUT$", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            CONSOLE_SCREEN_BUFFER_INFO info;
            int title = 0, password = 0;
            if (GetConsoleScreenBufferInfo(output, &info)) {
                SHORT row;
                for (row = info.srWindow.Top; row <= info.srWindow.Bottom; ++row) {
                    wchar_t line[501];
                    DWORD read_count, width = info.srWindow.Right - info.srWindow.Left + 1;
                    COORD at = {info.srWindow.Left, row};
                    if (width > 500) width = 500;
                    if (!ReadConsoleOutputCharacterW(output, line, width, at, &read_count)) continue;
                    line[read_count] = 0;
                    if (wcsstr(line, L"Encrypted archive")) title = 1;
                    if (wcsstr(line, L"password") || wcsstr(line, L"Password")) password = 1;
                }
            }
            if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
            if (title || ticks == 299) {
                INPUT_RECORD records[2] = {{0}, {0}};
                DWORD written;
                records[0].EventType = records[1].EventType = KEY_EVENT;
                records[0].Event.KeyEvent.bKeyDown = TRUE;
                records[0].Event.KeyEvent.wRepeatCount = records[1].Event.KeyEvent.wRepeatCount = 1;
                records[0].Event.KeyEvent.wVirtualKeyCode = records[1].Event.KeyEvent.wVirtualKeyCode = VK_RETURN;
                records[0].Event.KeyEvent.uChar.UnicodeChar = records[1].Event.KeyEvent.uChar.UnicodeChar = L'\r';
                ack->seen = title;
                ack->valid = title && password;
                encryption_smoke_trace("TUI notice seen=%d password=%d ticks=%u", title, password, ticks);
                if (!WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), records, 2, &written) || written != 2) ack->valid = 0;
                return 0;
            }
        }
        Sleep(10);
    }
    PostThreadMessageW(ack->ui_thread, WM_QUIT, 2, 0);
    return 0;
}
#endif

static int smoke_finish_encryption_job(ui_state *ui)
{
#ifdef _WIN32
    /* KillTimer can leave an already queued WM_TIMER. Static storage and an
     * explicit active guard keep that late callback harmless after return. */
    static encryption_smoke_ack ack;
    HANDLE acknowledger;
    memset(&ack, 0, sizeof(ack));
    ack.owner = (HWND)xxwidgets_widget_native_handle(ui->window);
    ack.ui_thread = GetCurrentThreadId();
    ack.native = desktop_shell(ui);
    if (ack.native) {
        ack.active = 1;
        if (!SetTimer(ack.owner, (UINT_PTR)&ack, 20, smoke_ack_encryption_native)) {
            ack.active = 0;
            return 0;
        }
        drain_job(ui);
        KillTimer(ack.owner, (UINT_PTR)&ack);
        ack.active = 0;
        encryption_smoke_trace("native drain finished seen=%d valid=%d", ack.seen, ack.valid);
        return ack.seen && ack.valid;
    }
    acknowledger = CreateThread(NULL, 0, smoke_ack_encryption, &ack, 0, NULL);
    if (!acknowledger) return 0;
    drain_job(ui);
    WaitForSingleObject(acknowledger, INFINITE);
    CloseHandle(acknowledger);
    encryption_smoke_trace("TUI drain finished seen=%d valid=%d", ack.seen, ack.valid);
    return ack.seen && ack.valid;
#else
    (void)ui;
    fputs("Encryption modal smoke acknowledgement requires the Win32 test backend.\n", stderr);
    return 0;
#endif
}

static int smoke_encryption(ui_state *ui)
{
    ui_job *job;
    xfu_entry encrypted = {0}, plain = {0};
    char *status, *metadata, *label;
    unsigned before = ui->encryption_notices;
    int okay;
    encryption_smoke_trace("begin backend=%d", (int)ui->backend);
    if (!password_archive_changed(ui, "encryption-smoke.arc") || xxwidgets_widget_set_text(ui->archive_path, "encryption-smoke.arc") != XXWIDGETS_OK ||
        xxwidgets_widget_set_visible(ui->window, 1) != XXWIDGETS_OK) {
        encryption_smoke_trace("FAILED initialize widgets");
        return 0;
    }
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job || !mutex_init(&job->mutex)) {
        free(job);
        return 0;
    }
    job->archive_path = copy_text("encryption-smoke.arc");
    if (!job->archive_path) {
        job_destroy(job);
        return 0;
    }
    job->request.command = XFU_COMMAND_LIST;
    job->result = 2;
    job->done = 1;
    encrypted.name = "encrypted.txt";
    encrypted.is_encrypted = true;
    plain.name = "plain.txt";
    job_entry(job, &encrypted);
    job_entry(job, &plain);
    job_encryption(job, XFU_ENCRYPTION_DETECTED, "encrypted.txt");
    job_encryption(job, XFU_ENCRYPTION_PASSWORD_REQUIRED, NULL);
    job_encryption(job, XFU_ENCRYPTION_PASSWORD_REQUIRED, "encrypted.txt");
    ui->job = job;
    set_busy(ui, 1);
    job->done = 0;
    drain_job(ui);
    if (ui->job != job || !ui->archive_encrypted || ui->encryption_notices != before) {
        encryption_smoke_trace("FAILED early banner");
        return 0;
    }
    encryption_smoke_trace("early banner passed; completing blocked listing");
    job->done = 1;
    if (!smoke_finish_encryption_job(ui)) {
        encryption_smoke_trace("FAILED blocked notice acknowledgement");
        return 0;
    }
    status = widget_text(ui->status);
    okay = !ui->job && !ui->busy && ui->archive_encrypted && ui->encryption_notices == before + 1 && xxwidgets_widget_has_focus(ui->password) == 1 && status &&
           strstr(status, "[Encrypted]");
    free(status);
    if (!okay || !select_source_member(ui, 0)) {
        encryption_smoke_trace("FAILED notice count/focus/banner or encrypted selection");
        return 0;
    }
    encryption_smoke_trace("blocked notice and Password focus passed");
    metadata = widget_text(ui->metadata);
    okay = metadata && strstr(metadata, "Encrypted | ");
    free(metadata);
    if (xxwidgets_widget_kind(ui->members) == XXWIDGETS_ARCHIVEBROWSER) {
        xxwidgets_archive_browser_entry entry;
        size_t source;
        okay = okay && xxwidgets_archivebrowser_get_selection(ui->members, &source, &entry) == XXWIDGETS_OK && entry.attributes && strstr(entry.attributes, "Encrypted");
    }
    if (!okay || !select_source_member(ui, 1)) {
        encryption_smoke_trace("FAILED encrypted metadata/attributes or plain selection");
        return 0;
    }
    metadata = widget_text(ui->metadata);
    okay = metadata && !strstr(metadata, "Encrypted | ");
    free(metadata);
    if (okay) {
        ui_job replacement = {0};
        char *previous_path = ui->file_types_path;
        ui->file_types_path = copy_text("encryption-smoke.arc");
        replacement.archive_path = ui->file_types_path;
        replacement.request.command = XFU_COMMAND_TEST;
        replacement.read_all = 1;
        replacement.entry_count = ui->listed_count;
        replacement.entries = (xfu_entry *)malloc(ui->listed_count * sizeof(*replacement.entries));
        okay = ui->file_types_path && replacement.entries;
        if (okay) {
            memcpy(replacement.entries, ui->listed_entries, ui->listed_count * sizeof(*replacement.entries));
            okay = keep_listing(ui, &replacement, 0);
            replacement.entries[0].is_encrypted = false;
            okay = okay && !keep_listing(ui, &replacement, 0);
        }
        free(replacement.entries);
        free(ui->file_types_path);
        ui->file_types_path = previous_path;
    }
    if (!okay || !password_archive_changed(ui, "plaintext-smoke.arc")) {
        encryption_smoke_trace("FAILED mixed metadata or changed-encryption listing invalidation");
        return 0;
    }
    encryption_smoke_trace("mixed metadata and changed-encryption listing passed");
    status = widget_text(ui->status);
    label = widget_text(ui->members_label);
    okay = !ui->archive_encrypted && status && !strstr(status, "Encrypted") && label && !strstr(label, "encrypted");
    free(status);
    free(label);
    if (!okay) {
        encryption_smoke_trace("FAILED plaintext archive reset");
        return 0;
    }
    /* An ordinary plain job must not produce a notice or an encrypted marker. */
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job || !mutex_init(&job->mutex)) {
        free(job);
        return 0;
    }
    job->archive_path = copy_text("plaintext-smoke.arc");
    if (!job->archive_path) {
        job_destroy(job);
        return 0;
    }
    xxwidgets_widget_set_text(ui->archive_path, job->archive_path);
    job->done = 1;
    job->request.command = XFU_COMMAND_LIST;
    ui->job = job;
    drain_job(ui);
    okay = !ui->job && !ui->archive_encrypted && ui->encryption_notices == before + 1;
    if (!okay) {
        encryption_smoke_trace("FAILED plaintext job suppression");
        return 0;
    }
    encryption_smoke_trace("plaintext reset/job passed; completing readable encrypted listing");
    /* Listing readable encrypted members also needs the informational notice
     * when the user has not supplied or recovered a usable password. */
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job || !mutex_init(&job->mutex)) {
        free(job);
        return 0;
    }
    job->archive_path = copy_text("plaintext-smoke.arc");
    if (!job->archive_path) {
        job_destroy(job);
        return 0;
    }
    job->done = 1;
    job->request.command = XFU_COMMAND_LIST;
    job_entry(job, &encrypted);
    job_encryption(job, XFU_ENCRYPTION_DETECTED, encrypted.name);
    ui->job = job;
    set_busy(ui, 1);
    if (!smoke_finish_encryption_job(ui) || ui->encryption_notices != before + 2 || xxwidgets_widget_has_focus(ui->password) != 1) {
        encryption_smoke_trace("FAILED readable encrypted notice/focus");
        return 0;
    }
    encryption_smoke_trace("readable encrypted notice passed");
    /* A supplied password suppresses only that informational notice. */
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job || !mutex_init(&job->mutex)) {
        free(job);
        return 0;
    }
    job->archive_path = copy_text("plaintext-smoke.arc");
    if (!job->archive_path) {
        job_destroy(job);
        return 0;
    }
    job->done = 1;
    job->request.command = XFU_COMMAND_LIST;
    job->request.password = "public-smoke-password";
    job_encryption(job, XFU_ENCRYPTION_DETECTED, NULL);
    ui->job = job;
    drain_job(ui);
    if (ui->encryption_notices != before + 2) {
        encryption_smoke_trace("FAILED supplied password suppression");
        return 0;
    }
    /* Cancellation cannot open a password dialog, even with a pending event. */
    job = (ui_job *)calloc(1, sizeof(*job));
    if (!job || !mutex_init(&job->mutex)) {
        free(job);
        return 0;
    }
    job->archive_path = copy_text("plaintext-smoke.arc");
    if (!job->archive_path) {
        job_destroy(job);
        return 0;
    }
    job->done = job->cancel_requested = 1;
    job->result = 1;
    job->request.command = XFU_COMMAND_TEST;
    job_encryption(job, XFU_ENCRYPTION_PASSWORD_REQUIRED, NULL);
    ui->job = job;
    drain_job(ui);
    okay = !ui->job && ui->encryption_notices == before + 2;
    xxwidgets_widget_set_visible(ui->window, 0);
    fprintf(stderr, "Encryption UI smoke: notice=%u focus=Password encrypted/plain markers=%s\n", ui->encryption_notices - before, okay ? "OK" : "FAILED");
    return okay;
}

static int smoke_widgets(ui_state *ui)
{
    if (ui->encryption_smoke) return smoke_encryption(ui);
    /* Unpack interpretations are independent choices, not an eight-level
     * inspection chain. Exercise a larger list and its empty placeholder. */
    {
        xx_list_t *supported = xx_format_get_supported_unpack_handle_types();
        xx_unpack_handle_t many[12];
        ui_job sample = {0};
        xx_var selected = {0};
        size_t i;
        int valid = supported && xx_list_count(supported) >= 12;
        for (i = 0; valid && i < 12; ++i) many[i] = *(const xx_unpack_handle_t *)xx_list_at(supported, i);
        sample.archive_path = "";
        sample.file_types = many;
        sample.type_count = 12;
        sample.selected_type = valid ? many[11] : (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        if (valid)
            valid = populate_file_types(ui, &sample) && xxwidgets_combobox_count(ui->file_type) == 12 && ui->file_type_count == 12 &&
                    xxwidgets_combobox_get_current(ui->file_type, &selected) == XXWIDGETS_OK && selected.type == XX_VAR_TYPE_UINT32 &&
                    selected.val.u32 == (uint32_t)many[11].type;
        sample.file_types = NULL;
        sample.type_count = 0;
        sample.selected_type = (xx_unpack_handle_t){XX_FILE_TYPE_UNKNOWN, XX_UNPACK_CARRIER_NONE};
        if (valid)
            valid = populate_file_types(ui, &sample) && xxwidgets_combobox_count(ui->file_type) == 1 && ui->file_type_count == 0 &&
                    ui->selected_type.type == XX_FILE_TYPE_UNKNOWN && !archive_actions(ui);
        xx_list_destroy(supported);
        if (!valid) return 0;
    }

    xxwidgets_archive_entry entries[] = {{"folder/", 0, 1},
                                         {"folder/hello.txt", 123, 0},
                                         {"Unicode-\xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82.bin", UINT64_C(4294967297), 0}},
                            selected;
    size_t index;
    char path[32];
    char *escaped = display_text("legacy-\x82\xff-\xc0\xaf-\xed\xa0\x80.txt");
    char *unicode = display_text(entries[2].path);
    /* Bidirectional controls and separators are escaped; their neighbours
     * (U+200D, U+2030, U+0627) and an accented letter are not. */
    char *bidi = display_text(
        "n\xc3\xa9\xe2\x80\xae"
        "evil\xe2\x81\xa6\xe2\x80\x8f\xd8\x9c\xe2\x80\xa8"
        "\xe2\x80\x8d\xe2\x80\xb0\xd8\xa7.txt");
    char *bidi_member = display_member_text(
        "a\xe2\x80\xaa"
        "b");
    int valid_display = escaped && unicode && bidi && bidi_member && !strcmp(escaped, "legacy-\\x82\\xFF-\\xC0\\xAF-\\xED\\xA0\\x80.txt") &&
                        !strcmp(unicode, entries[2].path) &&
                        !strcmp(bidi,
                                "n\xc3\xa9\\xE2\\x80\\xAE"
                                "evil\\xE2\\x81\\xA6\\xE2\\x80\\x8F\\xD8\\x9C\\xE2\\x80\\xA8"
                                "\xe2\x80\x8d\xe2\x80\xb0\xd8\xa7.txt") &&
                        !strcmp(bidi_member, "a[E2][80][AA]b");
    free(escaped);
    free(unicode);
    free(bidi);
    free(bidi_member);
    if (!valid_display) return 0;
    if (xxwidgets_app_backend(ui->app) != ui->backend) return 0;
    {
        char *snapshot = NULL;
        const char *raw = "smoke\nbyte\xff\\x0A";
        xxwidgets_status focused, hidden;
        if (!ui->password || xxwidgets_widget_kind(ui->password) != XXWIDGETS_EDIT || !ui->get_password || xxwidgets_widget_kind(ui->get_password) != XXWIDGETS_BUTTON)
            return 0;
        /* xxwidgets intentionally rejects focus under a hidden owner. The
         * lifecycle smoke normally hides its window; make it visible only
         * for this actual backend focus check, then restore the test setup. */
        if (xxwidgets_widget_set_visible(ui->window, 1) != XXWIDGETS_OK) return 0;
        focused = xxwidgets_widget_focus(ui->password);
        if (focused != XXWIDGETS_OK || xxwidgets_widget_focus(ui->get_password) != XXWIDGETS_OK) return 0;
        set_busy(ui, 1);
        if (xxwidgets_widget_focus(ui->get_password) != XXWIDGETS_INVALID_ARGUMENT) return 0;
        set_busy(ui, 0);
        if (xxwidgets_widget_focus(ui->get_password) != XXWIDGETS_OK) return 0;
        hidden = xxwidgets_widget_set_visible(ui->window, 0);
        if (focused != XXWIDGETS_OK || hidden != XXWIDGETS_OK) return 0;
        if (!set_automatic_password(ui, raw) || !password_snapshot(ui, &snapshot)) return 0;
        if (!snapshot || strcmp(snapshot, raw)) {
            free_password(snapshot);
            return 0;
        }
        free_password(snapshot);
        if (xxwidgets_widget_set_text(ui->password, "manual literal \\x0A") != XXWIDGETS_OK) return 0;
        password_edited(ui);
        if (!password_snapshot(ui, &snapshot)) return 0;
        if (!snapshot || strcmp(snapshot, "manual literal \\x0A")) {
            free_password(snapshot);
            return 0;
        }
        free_password(snapshot);
        {
            xxwidgets_event event = {0};
            event.type = XXWIDGETS_EVENT_CLICK;
            event.widget = ui->get_password;
            /* An empty/unopened path cannot queue recovery or clear input. */
            on_event(ui->app, &event, ui);
            if (ui->pending_command != XFU_COMMAND_NONE || ui->pending_password_retrieval || !password_snapshot(ui, &snapshot)) return 0;
            if (!snapshot || strcmp(snapshot, "manual literal \\x0A")) {
                free_password(snapshot);
                return 0;
            }
            free_password(snapshot);
        }
        ui->password_manual = 0;
        if (!set_automatic_password(ui, NULL)) return 0;
    }
    {
        int checked = 0;
        if (xx_get_settings() != ui->settings || !ui->advanced_visible || !ui->log_visible || xxwidgets_widget_get_value(ui->advanced, &checked) != XXWIDGETS_OK ||
            !checked)
            return 0;
    }
    {
        /* A job's main bar counts members and never moves back; its status
         * line shows how far the bytes of a pass over the stream have come. */
        static ui_job job;
        char *status;
        int value = -1, valid;
        memset(&job, 0, sizeof(job));
        job.request.command = XFU_COMMAND_TEST;
        job.status_counted = 1;
        job.status_name = copy_text("big.txt");
        if (!job.status_name) return 0;
        job_bar(ui, &job, 60);
        job_bar(ui, &job, 20);
        show_job_status(ui, &job, 0, 1, "Reading archive", 45);
        status = widget_text(ui->status);
        valid =
            xxwidgets_widget_get_value(ui->progress, &value) == XXWIDGETS_OK && value == 60 && status && !strcmp(status, "Testing: 0/1 | Reading archive 45% | big.txt");
        free(status);
        free(job.status_name);
        xxwidgets_widget_set_value(ui->progress, 0);
        if (!valid) return 0;
    }
#ifdef _WIN32
    if (desktop_shell(ui)) {
        HWND window = (HWND)xxwidgets_widget_native_handle(ui->window);
        HMENU tools = GetSubMenu(GetMenu(window), 2);
        int count = GetMenuItemCount(tools);
        UINT command = count > 0 ? GetMenuItemID(tools, count - 1) : (UINT)-1;
        wchar_t label[32];
        if (command == (UINT)-1 || !GetMenuStringW(tools, command, label, 32, MF_BYCOMMAND) || wcscmp(label, L"&Options...")) return 0;
        SendMessageW(window, WM_COMMAND, (WPARAM)command, 0);
        if (ui->pending_action != XFU_SHELL_OPTIONS) return 0;
        ui->pending_action = 0;
        {
            HMENU help = GetSubMenu(GetMenu(window), 3);
            about_smoke_state about = {window, ui->app, 0, 0};
            UINT command_about = GetMenuItemID(help, GetMenuItemCount(help) - 1);
            if (command_about == (UINT)-1) return 0;
            SendMessageW(window, WM_COMMAND, (WPARAM)command_about, 0);
            if (ui->pending_action != XFU_SHELL_ABOUT || !SetTimer(window, (UINT_PTR)&about, 20, smoke_close_about)) return 0;
            run_native_action(ui);
            KillTimer(window, (UINT_PTR)&about);
            if (!about.valid || !IsWindowEnabled(window)) return 0;
        }
        {
            HMENU help = GetSubMenu(GetMenu(window), 3);
            about_smoke_state formats = {window, ui->app, 0, 0};
            UINT command_formats = GetMenuItemID(help, 0);
            wchar_t formats_label[80];
            if (command_formats == (UINT)-1 || !GetMenuStringW(help, command_formats, formats_label, 80, MF_BYCOMMAND) ||
                wcscmp(formats_label, L"&Supported file types..."))
                return 0;
            SendMessageW(window, WM_COMMAND, (WPARAM)command_formats, 0);
            if (ui->pending_action != XFU_SHELL_FORMATS || !SetTimer(window, (UINT_PTR)&formats, 20, smoke_close_formats)) return 0;
            run_native_action(ui);
            KillTimer(window, (UINT_PTR)&formats);
            if (!formats.valid || !IsWindowEnabled(window)) return 0;
        }
        ui->pending_action = XFU_SHELL_LOG;
        run_native_action(ui);
        if (ui->log_visible || xxwidgets_settings_get_bool(ui->settings, UI_SETTING_LOG, 1)) return 0;
        ui->pending_action = XFU_SHELL_LOG;
        run_native_action(ui);
        if (!ui->log_visible || !xxwidgets_settings_get_bool(ui->settings, UI_SETTING_LOG, 0)) return 0;
    }
#endif
#ifdef _WIN32
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE && (!SendMessageW((HWND)xxwidgets_widget_native_handle(ui->window), WM_GETICON, ICON_BIG, 0) ||
                                                    !SendMessageW((HWND)xxwidgets_widget_native_handle(ui->window), WM_GETICON, ICON_SMALL, 0)))
        return 0;
#endif
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) {
        xxwidgets_archive_browser_entry members[3] = {0}, member;
        size_t i;
        for (i = 0; i < 3; ++i) {
            members[i].path = entries[i].path;
            members[i].size = entries[i].size;
            members[i].is_directory = entries[i].is_directory;
            members[i].flags = XXWIDGETS_ARCHIVE_SIZE_KNOWN;
        }
        if (xxwidgets_archivebrowser_set_entries(ui->members, members, 3) != XXWIDGETS_OK || xxwidgets_archivebrowser_count(ui->members) != 3 ||
            xxwidgets_archivebrowser_visible_count(ui->members) != 2 || xxwidgets_archivebrowser_set_directory(ui->members, "folder") != XXWIDGETS_OK ||
            xxwidgets_archivebrowser_visible_count(ui->members) != 1 || xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) != XXWIDGETS_OK ||
            index != 1 || member.size != 123 || xxwidgets_archivebrowser_up(ui->members) != XXWIDGETS_OK || xxwidgets_widget_set_value(ui->members, 1) != XXWIDGETS_OK ||
            xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) != XXWIDGETS_OK || index != 2 || member.size != UINT64_C(4294967297) ||
            xxwidgets_archivebrowser_set_entries(ui->members, NULL, 0) != XXWIDGETS_OK)
            return 0;
        {
            ui_job listing = {0};
            xfu_entry legacy = {0};
            int valid;
            listing.archive_path = "legacy.zip";
            legacy.name = "legacy-\x82\n.txt";
            job_entry(&listing, &legacy);
            valid = !listing.memory_error && populate_members(ui, &listing) && xxwidgets_archivebrowser_visible_count(ui->members) == 1 &&
                    xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) == XXWIDGETS_OK && index == 0 && !member.is_directory &&
                    !strcmp(member.path, "legacy-[82][0A].txt");
            free_entries(listing.entries, listing.entry_count);
            if (!valid || xxwidgets_archivebrowser_set_entries(ui->members, NULL, 0) != XXWIDGETS_OK) return 0;
        }
        {
            ui_job listing = {0};
            xfu_property properties[] = {{"CRC32", "75BCC38E"}, {"Method", "Deflate:Fastest"}};
            xfu_entry document = {0}, nested = {0};
            xxwidgets_event toggle = {.type = XXWIDGETS_EVENT_CHANGE, .widget = ui->advanced, .value = 1};
            document.name = "word/document.xml";
            document.properties = properties;
            document.property_count = 2;
            nested.name = "word/theme/theme1.xml";
            listing.archive_path = "document.docx";
            job_entry(&listing, &document);
            job_entry(&listing, &nested);
            if (listing.memory_error || !populate_members(ui, &listing) || xxwidgets_archivebrowser_visible_count(ui->members) != 1 ||
                xxwidgets_archivebrowser_set_directory(ui->members, "word") != XXWIDGETS_OK || xxwidgets_archivebrowser_visible_count(ui->members) != 2 ||
                xxwidgets_widget_set_value(ui->members, 1) != XXWIDGETS_OK || xxwidgets_widget_set_value(ui->advanced, 1) != XXWIDGETS_OK) {
                free_entries(listing.entries, listing.entry_count);
                return 0;
            }
            on_event(ui->app, &toggle, ui);
            if (!ui->advanced_visible || !xxwidgets_settings_get_bool(ui->settings, UI_SETTING_ADVANCED, 0) || xxwidgets_archivebrowser_column_count(ui->members) != 7 ||
                xxwidgets_listbox_count(ui->details) != 2 || strcmp(xxwidgets_archivebrowser_directory(ui->members), "word/") ||
                xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) != XXWIDGETS_OK || index != 0)
                return 0;
            xxwidgets_widget_set_value(ui->advanced, 0);
            on_event(ui->app, &toggle, ui);
            if (ui->advanced_visible || xxwidgets_settings_get_bool(ui->settings, UI_SETTING_ADVANCED, 1) || xxwidgets_archivebrowser_column_count(ui->members) != 5 ||
                xxwidgets_archivebrowser_get_selection(ui->members, &index, &member) != XXWIDGETS_OK || index != 0)
                return 0;
            {
                size_t rows[] = {0, 1}, sources[2], count = 0;
                if (xxwidgets_archivebrowser_set_selection(ui->members, rows, 2) != XXWIDGETS_OK || xxwidgets_archivebrowser_selection_count(ui->members) != 2 ||
                    xxwidgets_archivebrowser_selected_sources(ui->members, sources, 2, &count) != XXWIDGETS_OK || count != 2 || sources[0] != 0 || sources[1] != 1)
                    return 0;
                update_metadata(ui);
            }
            if (xxwidgets_archivebrowser_set_entries(ui->members, NULL, 0) != XXWIDGETS_OK) return 0;
        }
    } else if (xxwidgets_archiveview_set_entries(ui->members, entries, 3) != XXWIDGETS_OK || xxwidgets_archiveview_count(ui->members) != 3 ||
               xxwidgets_widget_set_value(ui->members, 2) != XXWIDGETS_OK || xxwidgets_archiveview_get_selection(ui->members, &index, &selected) != XXWIDGETS_OK ||
               index != 2 || selected.size != UINT64_C(4294967297) || xxwidgets_archiveview_clear(ui->members) != XXWIDGETS_OK)
        return 0;
    if (xxwidgets_widget_set_text(ui->output_dir, "test-output") != XXWIDGETS_OK || xxwidgets_widget_get_text(ui->output_dir, path, sizeof(path), NULL) != XXWIDGETS_OK ||
        strcmp(path, "test-output") || xxwidgets_widget_set_value(ui->progress, 73) != XXWIDGETS_OK || xxwidgets_app_poll(ui->app, 0) != XXWIDGETS_OK)
        return 0;
    return 1;
}

/* Exercise the actual controller with the roundtrip fixture in both backends. */
static void smoke_file_types(ui_state *ui)
{
    xx_var value = {0};
    const xx_meta_string *record = NULL;
    xxwidgets_event event = {0};
    size_t i;
    int valid = 1, next = -1, change_path = 0;
    if (ui->job || ui->pending_command != XFU_COMMAND_NONE || !ui->running) return;
    if (xxwidgets_combobox_get_current(ui->file_type, &value) != XXWIDGETS_OK || value.type != XX_VAR_TYPE_UINT32) valid = 0;
    if (ui->type_smoke_stage != 3) {
        static const xx_file_type_t handles[] = {XX_FILE_TYPE_GZ, XX_FILE_TYPE_TAR_GZ};
        if (xxwidgets_combobox_count(ui->file_type) != 2) valid = 0;
        for (i = 0; i < 2; ++i) {
            if (xxwidgets_combobox_get_record(ui->file_type, i, &record) != XXWIDGETS_OK || record->var.type != XX_VAR_TYPE_UINT32 ||
                record->var.val.u32 != (uint32_t)handles[i])
                valid = 0;
        }
    }
    switch (ui->type_smoke_stage) {
        case 0:
            valid = valid && value.val.u32 == XX_FILE_TYPE_TAR_GZ && ui->listed_count == 2;
            next = 0;
            break;
        case 1:
            valid = valid && value.val.u32 == XX_FILE_TYPE_GZ && ui->listed_count == 1 && ui->listed_entries[0].unpacked_size >= 2048;
            next = 1;
            break;
        case 2:
            valid = valid && value.val.u32 == XX_FILE_TYPE_TAR_GZ && ui->listed_count == 2;
            change_path = 1;
            break;
        case 3:
            valid = valid && value.val.u32 == XX_FILE_TYPE_ZIP && ui->listed_count == 2 && xxwidgets_combobox_count(ui->file_type) == 1;
            change_path = 2;
            break;
        case 4:
            valid = valid && value.val.u32 == XX_FILE_TYPE_TAR_GZ && ui->listed_count == 2;
            if (valid) {
                ui->exit_code = 0;
                ui->running = 0;
                return;
            }
            break;
        default: valid = 0; break;
    }
    if (valid && change_path) {
        char *path = widget_text(ui->archive_path);
        size_t length = path ? strlen(path) : 0;
        if (change_path == 1) {
            if (length < 7 || strcmp(path + length - 7, ".tar.gz")) valid = 0;
            else memcpy(path + length - 7, ".zip", 5);
        } else {
            char *grown;
            if (length < 4 || strcmp(path + length - 4, ".zip")) valid = 0;
            else if (!(grown = (char *)realloc(path, length + 4))) valid = 0;
            else {
                path = grown;
                memcpy(path + length - 4, ".tar.gz", 8);
            }
        }
        if (valid && xxwidgets_widget_set_text(ui->archive_path, path) != XXWIDGETS_OK) valid = 0;
        free(path);
        if (valid) {
            ui->type_chosen = 0;
            if (!clear_members(ui)) valid = 0;
            else ui->pending_command = XFU_COMMAND_LIST;
        }
    } else if (valid && next >= 0 && xxwidgets_widget_set_value(ui->file_type, next) == XXWIDGETS_OK) {
        event.type = XXWIDGETS_EVENT_SELECT;
        event.widget = ui->file_type;
        event.value = next;
        on_event(ui->app, &event, ui);
        valid = ui->listed_count == 0;
    } else valid = 0;
    if (valid) {
        ++ui->type_smoke_stage;
        return;
    }
    show_status(ui, "Unpack handle selection smoke failed.");
    ui->exit_code = 2;
    ui->running = 0;
}

#ifdef _WIN32
typedef struct progress_smoke_window {
    HWND owner, dialog;
} progress_smoke_window;
static BOOL CALLBACK find_progress_smoke(HWND window, LPARAM data)
{
    progress_smoke_window *found = (progress_smoke_window *)data;
    wchar_t title[80];
    if (GetWindow(window, GW_OWNER) != found->owner) return TRUE;
    GetWindowTextW(window, title, 80);
    if (!wcscmp(title, L"Extracting archive")) {
        found->dialog = window;
        return FALSE;
    }
    return TRUE;
}
#endif

static int drive_progress_smoke(ui_state *ui)
{
#ifdef _WIN32
    HWND dialog = NULL;
    int visible = 0;
    if (ui->backend == XXWIDGETS_BACKEND_NATIVE) {
        progress_smoke_window found = {(HWND)xxwidgets_widget_native_handle(ui->window), NULL};
        EnumThreadWindows(GetCurrentThreadId(), find_progress_smoke, (LPARAM)&found);
        dialog = found.dialog;
        visible = dialog && IsWindowVisible(dialog);
        if (visible && !ui->progress_smoke_shown) {
            HWND bar = NULL;
            int count = 0, busy = 0;
            if (IsWindowEnabled(found.owner)) return 0;
            while ((bar = FindWindowExW(dialog, bar, PROGRESS_CLASSW, NULL))) {
                ++count;
                if (IsWindowVisible(bar)) ++busy;
            }
            if (count != XX_PD_LEVELS || busy < 2) return 0;
        }
    } else {
        HANDLE output = CreateFileW(L"CONOUT$", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        CONSOLE_SCREEN_BUFFER_INFO info;
        int row;
        if (output == INVALID_HANDLE_VALUE) return 0;
        if (!GetConsoleScreenBufferInfo(output, &info)) {
            CloseHandle(output);
            return 0;
        }
        for (row = info.srWindow.Top; row <= info.srWindow.Bottom && !visible; ++row) {
            WCHAR line[501];
            DWORD read_count, width = (DWORD)(info.srWindow.Right - info.srWindow.Left + 1);
            COORD position = {info.srWindow.Left, (SHORT)row};
            if (width > 500) width = 500;
            if (!ReadConsoleOutputCharacterW(output, line, width, position, &read_count)) {
                CloseHandle(output);
                return 0;
            }
            line[read_count] = 0;
            visible = wcsstr(line, L"Extracting archive") != NULL;
        }
        CloseHandle(output);
    }
    if (!visible) return 1;
    if (progress_clock() - ui->progress_smoke_started <= 1000) return 0;
    ui->progress_smoke_shown = 1;
    mutex_lock(&ui->job->mutex);
    ui->job->smoke_progress_shown = 1;
    mutex_unlock(&ui->job->mutex);
    if (ui->progress_smoke == 3 && !ui->progress_smoke_cancelled) {
        if (dialog) {
            if (!PostMessageW(dialog, WM_CLOSE, 0, 0)) return 0;
        } else {
            INPUT_RECORD record = {0};
            DWORD written;
            record.EventType = KEY_EVENT;
            record.Event.KeyEvent.bKeyDown = TRUE;
            record.Event.KeyEvent.wRepeatCount = 1;
            record.Event.KeyEvent.wVirtualKeyCode = VK_ESCAPE;
            if (!WriteConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &record, 1, &written) || written != 1) return 0;
        }
        ui->progress_smoke_cancelled = 1;
    }
    return 1;
#elif defined(__APPLE__)
    int visible = ui->smoke_dialog && xxwidgets_widget_is_visible(ui->smoke_dialog);
    if (!visible) return 1;
    if (progress_clock() - ui->progress_smoke_started <= 1000) return 0;
    ui->progress_smoke_shown = 1;
    mutex_lock(&ui->job->mutex);
    ui->job->smoke_progress_shown = 1;
    mutex_unlock(&ui->job->mutex);
    return 1;
#else
    (void)ui;
    return 0;
#endif
}

#ifdef __APPLE__
/* Notes the process dialog for drive_progress_smoke; cancels it as its close
 * box does when that is the check. */
static int progress_smoke_poll(xxwidgets_widget *window, void *user)
{
    ui_state *ui = (ui_state *)user;
    ui->smoke_dialog = window;
    if (ui->progress_smoke != 3 || !ui->progress_smoke_shown || ui->progress_smoke_cancelled) return 0;
    ui->progress_smoke_cancelled = 1;
    return 1;
}

#include "ui_smoke_macos.h"
#endif

int xfu_ui_run(int argc, char **argv, xxwidgets_backend backend)
{
    ui_state ui;
    const char *archive = "", *output = ".", *password = NULL;
    xfu_command startup = XFU_COMMAND_NONE;
    int i, have_archive = 0, have_command = 0, end_options = 0, have_handle = 0;
    xxfc_status_t settings_load_status;
#ifdef _WIN32
    /* Further archive paths (several files dropped on the program icon). */
    const char *more_archives[64];
    int more_count = 0;
    smoke_console console;
    memset(&console, 0, sizeof(console));
    console.input = console.output = INVALID_HANDLE_VALUE;
#endif
    memset(&ui, 0, sizeof(ui));
    ui.backend = backend;
#ifdef SIGXFSZ
    /* A write past the file size limit fails (EFBIG), as a full disk does,
     * instead of ending the process. */
    signal(SIGXFSZ, SIG_IGN);
#endif
    /* Test invocations must report failure through their exit code, including
     * invalid startup arguments, without waiting for a modal error dialog. */
    for (i = 1; i < argc && strcmp(argv[i], "--"); ++i)
        if (!strcmp(argv[i], "--smoke-test") || !strcmp(argv[i], "--smoke-encryption") || !strcmp(argv[i], "--smoke-file-types") ||
            !strcmp(argv[i], "--smoke-password-embedded") || !strcmp(argv[i], "--smoke-password-manual") || !strcmp(argv[i], "--smoke-password-retrieve") ||
            !strncmp(argv[i], "--smoke-progress-", 17) || !strncmp(argv[i], "--smoke-gui=", 12))
            ui.smoke = 1;
    if (!xxwidgets_tr_arguments(&argc, argv, &ui.translation)) {
        if (!ui.smoke) report(backend, "--translation requires a catalog file.", 1);
        return 2;
    }
    for (i = 1; i < argc; ++i) {
        const char *argument = argv[i];
        if (!end_options && !strcmp(argument, "--help")) {
            if (!ui.smoke) report(backend, ui_usage, 0);
            return 0;
        }
        if (!end_options && !strcmp(argument, "--smoke-test")) {
            ui.smoke = 1;
            continue;
        }
        if (!end_options && !strcmp(argument, "--smoke-encryption")) {
            ui.smoke = ui.encryption_smoke = 1;
            continue;
        }
#ifdef __APPLE__
        if (!end_options && !strncmp(argument, "--smoke-gui=", 12) && backend == XXWIDGETS_BACKEND_NATIVE) {
            ui.smoke = 1;
            ui.gui_smoke = argument + 12;
            continue;
        }
#endif
        if (!end_options && !strcmp(argument, "--smoke-file-types")) {
            ui.smoke = ui.type_smoke = 1;
            continue;
        }
        if (!end_options &&
            (!strcmp(argument, "--smoke-password-embedded") || !strcmp(argument, "--smoke-password-manual") || !strcmp(argument, "--smoke-password-retrieve"))) {
            ui.smoke = 1;
            ui.password_smoke = !strcmp(argument, "--smoke-password-embedded") ? 1 : !strcmp(argument, "--smoke-password-manual") ? 2 : 3;
            continue;
        }
        if (!end_options && (!strcmp(argument, "--smoke-progress-fast") || !strcmp(argument, "--smoke-progress-slow") || !strcmp(argument, "--smoke-progress-cancel"))) {
            ui.smoke = 1;
            ui.progress_smoke = !strcmp(argument, "--smoke-progress-fast") ? 1 : !strcmp(argument, "--smoke-progress-slow") ? 2 : 3;
            continue;
        }
        if (!end_options && !strcmp(argument, "--")) {
            end_options = 1;
            continue;
        }
        if (!end_options && (!strcmp(argument, "--handle") || !strncmp(argument, "--handle=", 9))) {
            const char *name = argument[8] == '=' ? argument + 9 : i + 1 < argc ? argv[++i] : NULL;
            if (have_handle || !parse_unpack_handle(name, &ui.startup_handle)) {
                if (!ui.smoke) report(backend, "--handle: specify one supported unpack handle name or enum ID.", 1);
                return 2;
            }
            have_handle = 1;
            continue;
        }
        if (!end_options && !strncmp(argument, "-o", 2) && argument[2]) {
            output = argument + 2;
            continue;
        }
        if (!end_options && !strncmp(argument, "-p", 2)) {
            if (password) {
                if (!ui.smoke) report(backend, "Give the password only once (-p<password>).", 1);
                return 2;
            }
            password = argument + 2;
            continue;
        }
        if (!end_options && argument[0] == '-') {
            if (!ui.smoke) report(backend, "Unknown option. Use --help for usage.", 1);
            return 2;
        }
        if (!have_archive && !have_command && xfu_parse_command(argument) != XFU_COMMAND_NONE) {
            startup = xfu_parse_command(argument);
            have_command = 1;
            if (startup == XFU_COMMAND_ADD) {
                if (!ui.smoke)
                    report(backend,
                           "XFileUnpacker opens existing archives only. "
                           "Create archives with the console tool: xfu a <archive> <file>...",
                           1);
                return 2;
            }
            continue;
        }
        if (!have_archive) {
            archive = argument;
            have_archive = 1;
            continue;
        }
#ifdef _WIN32
        if (backend == XXWIDGETS_BACKEND_NATIVE && !ui.smoke && !have_command) {
            if (more_count < (int)(sizeof(more_archives) / sizeof(more_archives[0]))) more_archives[more_count] = argument;
            ++more_count;
            continue;
        }
#endif
        if (!ui.smoke) report(backend, "Unexpected argument. Use --help for usage.", 1);
        return 2;
    }
    if (have_command && !have_archive) {
        if (!ui.smoke) report(backend, "A command requires an archive path.", 1);
        return 2;
    }
    if (have_handle && !have_archive) {
        if (!ui.smoke) report(backend, "--handle requires an archive path.", 1);
        return 2;
    }
#ifdef _WIN32
    if (more_count && (have_command || have_handle || password)) {
        report(backend, "Commands, --handle and -p take one archive path. Use --help for usage.", 1);
        return 2;
    }
#endif
    /* The fields hold UTF-8 text; say so before the interface takes the
     * screen (the terminal edition's alternate screen would hide it). */
    if (archive && !utf8_text(archive)) {
        if (!ui.smoke) report(backend, "The archive path is not valid UTF-8; rename it to open it here, or open it with xfu.", 1);
        return 2;
    }
    if (output && !utf8_text(output)) {
        if (!ui.smoke) report(backend, "The output folder is not valid UTF-8 text: choose another folder.", 1);
        return 2;
    }
    if (have_archive && startup == XFU_COMMAND_NONE) startup = XFU_COMMAND_LIST;
    if (ui.type_smoke && (!have_archive || startup != XFU_COMMAND_LIST)) {
        return 2;
    }
    if (ui.progress_smoke && (!have_archive || startup != XFU_COMMAND_EXTRACT)) {
        return 2;
    }
    if (ui.password_smoke && (!have_archive || startup != XFU_COMMAND_LIST || (ui.password_smoke == 1 && password))) {
        return 2;
    }
    ui.password_smoke_expected = password;
#ifdef _WIN32
    if (ui.smoke && backend == XXWIDGETS_BACKEND_TUI && !smoke_console_create(&console)) {
        smoke_console_destroy(&console);
        return 2;
    }
#endif
    ui.settings = ui.smoke ? xx_settings_create_memory() : xx_settings_create_native("horsicq", "XFileUnpacker");
    if (!ui.settings) {
        if (!ui.smoke) report(backend, "Cannot create application settings.", 1);
        ui.exit_code = 2;
        goto cleanup;
    }
    ui.previous_settings = xx_get_settings();
    xx_set_settings(ui.settings);
    settings_load_status = xx_settings_load(ui.settings);
    if (ui.smoke && !have_archive &&
        (xxwidgets_settings_set_bool(ui.settings, UI_SETTING_ADVANCED, 1) != XXWIDGETS_OK ||
         xxwidgets_settings_set_bool(ui.settings, UI_SETTING_LOG, 1) != XXWIDGETS_OK)) {
        ui.exit_code = 2;
        goto cleanup;
    }
    ui.advanced_visible = xxwidgets_settings_get_bool(ui.settings, UI_SETTING_ADVANCED, 0);
    ui.log_visible = xxwidgets_settings_get_bool(ui.settings, UI_SETTING_LOG, 0);
    /* Force (salvage on Extract) defaults on, so a damaged member keeps what
     * decoded rather than being dropped unless the user unticks it. */
    ui.force_enabled = xxwidgets_settings_get_bool(ui.settings, UI_SETTING_FORCE, 1);
    if (!create_ui(&ui, archive, output)) {
        if (ui.translation_failed) {
            char message[128];
            if (ui.translation_line) snprintf(message, sizeof(message), "Cannot read the translation catalog: line %zu is damaged.", ui.translation_line);
            else snprintf(message, sizeof(message), "Cannot read the translation catalog.");
            if (ui.smoke) fprintf(stderr, "%s\n", message);
            else report(backend, message, 1);
        } else if (!ui.smoke) report(backend, "Cannot open the interface. Run the terminal edition in an interactive terminal.", 1);
        ui.exit_code = 2;
        goto cleanup;
    }
    if (!password_archive_changed(&ui, archive) || (password && !set_automatic_password(&ui, password))) {
        ui.exit_code = 2;
        goto cleanup;
    }
    if (ui.encryption_smoke && have_archive) {
        ui.exit_code = 2;
        goto cleanup;
    }
    if (have_handle) {
        ui.pending_type_path = copy_text(archive);
        if (!ui.pending_type_path) {
            ui.exit_code = 2;
            goto cleanup;
        }
        ui.selected_type = ui.startup_handle;
        ui.type_chosen = ui.startup_handle.type != XX_FILE_TYPE_UNKNOWN;
        ui.startup_handle_pending = 1;
    }
    if (password) ui.password_manual = 1;
    if (ui.translation_missing) show_status(&ui, "Cannot load the chosen language. Using English.");
    if (settings_load_status != XXFC_OK) show_status(&ui, XXTR("Cannot load application settings. Using defaults."));
#ifdef _WIN32
    if (more_count) {
        int opened = 0, limit = more_count < (int)(sizeof(more_archives) / sizeof(more_archives[0])) ? more_count : (int)(sizeof(more_archives) / sizeof(more_archives[0]));
        for (i = 0; i < limit; ++i) opened += open_in_new_window(more_archives[i]);
        if (opened != more_count) {
            char message[256];
            snprintf(message, sizeof(message), XXTRF("Opened %d of %d further files in new windows."), opened, more_count);
            show_status(&ui, message);
        }
    }
#endif
#ifdef XFU_DESKTOP_SHELL
    if (desktop_shell(&ui) && (!load_standard_keys(&ui) || !install_native_shortcuts(&ui))) {
        ui.exit_code = 2;
        goto cleanup;
    }
#endif
    ui.running = 1;
    resize_terminal(&ui);
#ifdef __APPLE__
    if (ui.progress_smoke && xxwidgets_app_set_modal_poll(ui.app, progress_smoke_poll, &ui) != XXWIDGETS_OK) {
        ui.exit_code = 2;
        goto cleanup;
    }
    if (ui.gui_smoke) {
        int passed = have_archive && smoke_gui(&ui, archive);
        ui.exit_code = passed ? 0 : 2;
        ui.running = 0;
    } else
#endif
    if (ui.smoke && !have_archive) {
        ui.exit_code = smoke_widgets(&ui) ? 0 : 2;
        ui.running = 0;
    } else if (ui.password_smoke == 3) {
        /* Retrieve before ordinary startup LIST, which would otherwise use
         * the caller's deliberately incorrect smoke password. */
        ui.retrieve_smoke_click = 1;
    } else if (startup != XFU_COMMAND_NONE && !start_job(&ui, startup)) {
        if (ui.smoke) {
            ui.exit_code = 2;
            ui.running = 0;
        }
    }
    while (ui.running) {
        xxwidgets_status status;
        resize_terminal(&ui);
        status = xxwidgets_app_poll(ui.app, 30);
        if (status != XXWIDGETS_OK) {
            ui.exit_code = 2;
            ui.closing = 1;
            cancel_job(&ui);
            if (!ui.job) break;
        }
#ifdef __APPLE__
        sync_shell(&ui);
#endif
#ifdef XFU_DESKTOP_SHELL
        if (desktop_shell(&ui) && ui.context_pending) {
            ui.context_pending = 0;
            if (!ui.closing && !xfu_native_shell_archive_menu(ui.shell, ui.members, ui.context_x, ui.context_y, ui.busy))
                show_status(&ui, XXTR("Cannot show the archive context menu."));
        }
        if (desktop_shell(&ui) && ui.pending_action) run_native_action(&ui);
#endif
        if (ui.retrieve_smoke_click && !ui.job && !ui.closing) {
            xxwidgets_event event = {0};
            ui.retrieve_smoke_click = 0;
            event.type = XXWIDGETS_EVENT_CLICK;
            event.widget = ui.get_password;
            on_event(ui.app, &event, &ui);
            if (!ui.pending_password_retrieval || ui.pending_command != XFU_COMMAND_LIST) {
                ui.exit_code = 2;
                ui.running = 0;
            }
        }
        if (ui.running && ui.pending_command != XFU_COMMAND_NONE && !ui.job && !ui.closing) {
            xfu_command command = ui.pending_command;
            ui.pending_command = XFU_COMMAND_NONE;
            if (!start_job(&ui, command)) {
                ui.busy_focus = NULL;
                if (ui.smoke) {
                    ui.exit_code = 2;
                    ui.running = 0;
                }
            } else if (ui.password_smoke == 3 && ui.job && ui.job->retrieve_password) {
                xxwidgets_event event = {0};
                /* An in-flight click cannot queue another operation. */
                event.type = XXWIDGETS_EVENT_CLICK;
                event.widget = ui.get_password;
                on_event(ui.app, &event, &ui);
                if (ui.pending_password_retrieval || ui.pending_command != XFU_COMMAND_NONE) {
                    ui.exit_code = 2;
                    ui.running = 0;
                    cancel_job(&ui);
                } else if (ui.password_smoke_stage == 3) {
                    /* Change away and back: equality of the final path alone
                     * must not make an earlier recovery result current. */
                    event.type = XXWIDGETS_EVENT_CHANGE;
                    event.widget = ui.archive_path;
                    if (xxwidgets_widget_set_text(ui.archive_path, "UI-stale-password-retrieval.invalid") != XXWIDGETS_OK) {
                        ui.exit_code = 2;
                        ui.running = 0;
                        cancel_job(&ui);
                    } else {
                        on_event(ui.app, &event, &ui);
                        if (xxwidgets_widget_set_text(ui.archive_path, ui.job->archive_path) != XXWIDGETS_OK) {
                            ui.exit_code = 2;
                            ui.running = 0;
                            cancel_job(&ui);
                        } else on_event(ui.app, &event, &ui);
                    }
                } else if (ui.password_smoke_stage == 4) cancel_job(&ui);
            }
        }
        drain_job(&ui);
#ifndef _WIN32
        /* A modal dialog's own event handler swallows the main window's
         * RESIZE; its new size in cells is still recorded, so check it here. */
        resize_native(&ui);
#endif
        if (ui.type_smoke) smoke_file_types(&ui);
        if (ui.browse_requested) {
            ui.browse_requested = 0;
            /* Choosing an archive opens it, as File > Open does on Windows. */
            if (!ui.job && !ui.closing && browse_file(&ui, ui.archive_path)) ui.pending_command = XFU_COMMAND_LIST;
            else {
                ui.busy_focus = NULL;
                if (!ui.smoke) xxwidgets_widget_focus(ui.archive_browse);
            }
        }
        /* After a dialog, focus returns to the button that opened it. */
        if (ui.options_requested) {
            ui.options_requested = 0;
            show_options(&ui);
            if (!ui.smoke) xxwidgets_widget_focus(ui.options);
        }
        if (ui.formats_requested) {
            ui.formats_requested = 0;
            show_supported_types(&ui);
            if (!ui.smoke) xxwidgets_widget_focus(ui.formats_button);
        }
        if (ui.about_requested) {
            ui.about_requested = 0;
            if (xxwidgets_about_dialog_show(ui.about, ui.window) != XXWIDGETS_OK) show_status(&ui, XXTR("Cannot show the About dialog."));
            else if (!ui.smoke) xxwidgets_widget_focus(ui.about_button);
        }
    }
    if (!ui.smoke && desktop_shell(&ui) && xxwidgets_settings_get_bool(ui.settings, UI_SETTING_KEEP_SIZE, 0)) {
        xxwidgets_rect size;
        char text[32];
        if (xxwidgets_widget_get_rect(ui.window, &size) == XXWIDGETS_OK && size.width >= SHELL_MIN_COLUMNS && size.height >= NATIVE_MIN_ROWS) {
            snprintf(text, sizeof(text), "%d,%d", size.width, size.height);
            (void)save_setting_text(&ui, UI_SETTING_WINDOW_SIZE, text);
        }
    }
cleanup:
    if (ui.job) {
        cancel_job(&ui);
        job_destroy(ui.job);
    }
    free_entries(ui.listed_entries, ui.listed_count);
    free(ui.browser_sources);
    free(ui.file_types_path);
    free(ui.offered_types);
    free(ui.members_archive);
    free(ui.pending_type_path);
    free(ui.password_archive);
    free(ui.password_listed_archive);
    ui.password_updating = 1;
    if (ui.password) xxwidgets_widget_set_text(ui.password, "");
    free_password(ui.automatic_password);
    free_password(ui.automatic_password_display);
    ui.automatic_password = ui.automatic_password_display = NULL;
#ifdef __APPLE__
    xxwidgets_recent_files_destroy(ui.recent);
    free(ui.recent_path);
    free(ui.smoke_copied);
    free(ui.smoke_revealed);
    free(ui.last_output);
#endif
#ifdef XFU_DESKTOP_SHELL
    xfu_native_shell_destroy(ui.shell);
#endif
    if (ui.app) {
        xxwidgets_app_quit(ui.app, ui.exit_code);
        xxwidgets_tr_bind(NULL);
        if (xxwidgets_app_destroy(ui.app) != XXWIDGETS_OK) ui.exit_code = 2;
    }
    if (ui.about && xxwidgets_about_dialog_destroy(ui.about) != XXWIDGETS_OK) ui.exit_code = 2;
    if (ui.settings) {
        xx_set_settings(ui.previous_settings);
        xx_settings_destroy(ui.settings);
    }
#ifdef _WIN32
    if (ui.smoke && backend == XXWIDGETS_BACKEND_TUI) smoke_console_destroy(&console);
#endif
    return ui.exit_code;
}
