#ifndef XFILEUNPACKER_NATIVE_SHELL_H
#define XFILEUNPACKER_NATIVE_SHELL_H

#include <xxwidgets/xxwidgets.h>
#ifdef __APPLE__
#include <xxwidgets/xxwidgets_recent_files.h>
#endif

typedef struct xfu_native_shell xfu_native_shell;
typedef enum xfu_shell_action {
    XFU_SHELL_OPEN = 1,
    XFU_SHELL_EXTRACT,
    XFU_SHELL_TEST,
    XFU_SHELL_COPY,
    XFU_SHELL_INFO,
    XFU_SHELL_LOG,
    XFU_SHELL_CANCEL,
    XFU_SHELL_QUIT,
    XFU_SHELL_ROOT,
    XFU_SHELL_REFRESH,
    XFU_SHELL_ABOUT,
    XFU_SHELL_OPEN_PATH,
    XFU_SHELL_ENTER_FOLDER,
    XFU_SHELL_UP,
    XFU_SHELL_OPTIONS,
    XFU_SHELL_EXTRACT_SELECTED,
    XFU_SHELL_FORMATS,
    /* Not a menu command: a further dropped file, opened in another window. */
    XFU_SHELL_OPEN_NEW_WINDOW,
    /* The macOS menu bar only. */
    XFU_SHELL_REVEAL_ARCHIVE,
    XFU_SHELL_REVEAL_OUTPUT,
    XFU_SHELL_SELECT_ALL,
    XFU_SHELL_SELECT_NONE,
    XFU_SHELL_ADVANCED,
    XFU_SHELL_FORCE,
    XFU_SHELL_GET_PASSWORD,
    XFU_SHELL_CLEAR_LOG,
    XFU_SHELL_SHORTCUTS,
    /* File > Open recent: one action per listed path, then Clear. */
    XFU_SHELL_RECENT_FIRST = 1000,
    XFU_SHELL_RECENT_CLEAR = 1999
} xfu_shell_action;
typedef struct xfu_shell_button {
    xxwidgets_widget *widget;
    xfu_shell_action action;
} xfu_shell_button;
typedef void (*xfu_shell_callback)(void *user, xfu_shell_action action, const char *path);

int xfu_native_shell_attach(xxwidgets_widget *window, const xfu_shell_button *buttons, size_t count, xfu_shell_callback callback, void *user,
                            xfu_native_shell **out_shell);
void xfu_native_shell_set_busy(xfu_native_shell *shell, int busy);
void xfu_native_shell_set_archive_enabled(xfu_native_shell *shell, int enabled);
int xfu_native_shell_archive_menu(xfu_native_shell *shell, xxwidgets_widget *browser, int x, int y, int busy);
void xfu_native_shell_destroy(xfu_native_shell *shell);
/* Resizable, scrollable read-only record information with selectable text. */
/* Keeps the window above those of other programs. */
void xfu_native_shell_set_on_top(xxwidgets_widget *window, int on_top);
void xfu_native_shell_information(xxwidgets_widget *window, const char *text);

#ifdef __APPLE__
/* Applies menu changes the library could not take yet; call once per loop. */
void xfu_native_shell_sync(xfu_native_shell *shell);
/* The list is borrowed; call again after each change to it. */
void xfu_native_shell_set_recent(xfu_native_shell *shell, const xxwidgets_recent_files *recent);
/* Key combinations shown beside the menu items. */
void xfu_native_shell_set_shortcuts(xfu_native_shell *shell, const xxwidgets_shortcut *shortcuts, size_t count);
/* The Name column takes the width the others leave, as on Windows, whenever
 * the list or its set of columns changed size. */
void xfu_native_shell_fit_columns(xfu_native_shell *shell, xxwidgets_widget *browser);
int xfu_native_shell_open_window(const char *path);
/* A check mark beside a menu item. */
void xfu_native_shell_set_checked(xfu_native_shell *shell, xfu_shell_action action, int checked);
/* Shows a file or folder in the Finder; 0 when it is not there. */
int xfu_native_shell_reveal(const char *path);
/* A message over the empty member list; NULL removes it. */
void xfu_native_shell_set_hint(xfu_native_shell *shell, xxwidgets_widget *browser, const char *text);
/* The menu commands and their key combinations, one per line (caller frees). */
char *xfu_native_shell_shortcuts_text(const xfu_native_shell *shell);
/* shortcuts.ini beside the program (caller frees), or NULL. */
char *xfu_native_shell_shortcuts_path(void);
#define XFU_SHELL_ARCHIVE_MENU_MAX 16
/* The context menu's items as xxwidgets_popup_menu takes them. */
size_t xfu_native_shell_archive_menu_items(const xfu_native_shell *shell, xxwidgets_widget *browser, int busy, const char **items, xfu_shell_action *actions);
/* Smoke tests: the state of a menu bar item (-1 missing, 0 disabled, 1
 * enabled), choosing it when asked; and a key press sent to the window. */
int xfu_native_shell_smoke_menu(xfu_native_shell *shell, int action, int choose);
int xfu_native_shell_smoke_on_top(xxwidgets_widget *window);
int xfu_native_shell_smoke_has_menu(xfu_native_shell *shell, const char *title);
/* By how many points the caption of a control is too long for it. */
int xfu_native_shell_smoke_cut(xxwidgets_widget *widget);
int xfu_native_shell_smoke_heading(xxwidgets_widget *members, int column, const char *title);
int xfu_native_shell_smoke_checked(xfu_native_shell *shell, int action);
int xfu_native_shell_smoke_hint(const xfu_native_shell *shell);
void xfu_native_shell_smoke_key(xfu_native_shell *shell, const char *key, int command, int shift);
#endif

#endif
