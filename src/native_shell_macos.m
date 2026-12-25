/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * macOS counterpart of native_shell.c: the same menus, toolbar pictures and
 * archive context menu as the Windows desktop edition, built on xxwidgets. */
#include "native_shell.h"
#include <xxwidgets/xxwidgets_tr.h>
#include <xxwidgets/xxwidgets_forms.h>
#include <stdlib.h>
#include <string.h>
#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#define SHELL_SHORTCUTS 32
#define SHELL_MENU_ITEMS (XXWIDGETS_RECENT_FILES_MAX_LIMIT + 64)

struct xfu_native_shell {
    xxwidgets_widget *window;
    xfu_shell_callback callback;
    void *user;
    int busy, archive_enabled;
    int menu_stale; /* The menu must be set again; a busy library postpones it. */
    const xxwidgets_recent_files *recent;
    int actions[SHELL_MENU_ITEMS]; /* Action of each menu entry; 0 is a separator. */
    size_t action_count;
    NSMenu *decorated; /* The menu whose items already show their shortcuts. Not retained. */
    struct {
        int action;
        unsigned int key, modifiers;
    } shortcuts[SHELL_SHORTCUTS];
    size_t shortcut_count;
    int checked[8]; /* Actions shown with a check mark; 0 is unused. */
    NSTextField *hint; /* Owned by the list's scroll view. */
    CGFloat fitted_width; /* List width and column count the Name column was last fitted to. */
    NSUInteger fitted_columns;
};

static void line(CGFloat x1, CGFloat y1, CGFloat x2, CGFloat y2)
{
    NSBezierPath *path = [NSBezierPath bezierPath];
    [path setLineWidth:2];
    [path setLineCapStyle:NSLineCapStyleRound];
    [path moveToPoint:NSMakePoint(x1, y1)];
    [path lineToPoint:NSMakePoint(x2, y2)];
    [path stroke];
}

static void polygon(const CGFloat *points, size_t count)
{
    NSBezierPath *path = [NSBezierPath bezierPath];
    size_t i;
    [path setLineWidth:1];
    [path setLineJoinStyle:NSLineJoinStyleRound];
    for (i = 0; i < count; ++i) {
        NSPoint point = NSMakePoint(points[2 * i], points[2 * i + 1]);
        if (i) [path lineToPoint:point];
        else [path moveToPoint:point];
    }
    [path closePath];
    [path fill];
    [path stroke];
}

/* The pictures of draw_icon in native_shell.c, in a flipped 28 x 28 square. */
static void draw_icon(xfu_shell_action action)
{
    NSColor *color = [NSColor colorWithSRGBRed:30 / 255.0 green:105 / 255.0 blue:180 / 255.0 alpha:1];
    if (action == XFU_SHELL_TEST) color = [NSColor colorWithSRGBRed:20 / 255.0 green:145 / 255.0 blue:70 / 255.0 alpha:1];
    else if (action == XFU_SHELL_OPEN || action == XFU_SHELL_INFO) color = [NSColor colorWithSRGBRed:225 / 255.0 green:166 / 255.0 blue:20 / 255.0 alpha:1];
    [color set];
    switch (action) {
        case XFU_SHELL_OPEN: {
            const CGFloat folder[] = {1, 6, 10, 6, 13, 9, 26, 9, 26, 23, 1, 23};
            polygon(folder, 6);
            break;
        }
        case XFU_SHELL_EXTRACT: {
            const CGFloat arrow[] = {4, 13, 23, 13, 13.5, 22};
            NSRectFill(NSMakeRect(11, 2, 5, 12));
            polygon(arrow, 3);
            line(1, 20, 1, 26);
            line(1, 26, 26, 26);
            line(26, 26, 26, 20);
            break;
        }
        case XFU_SHELL_TEST: {
            const CGFloat tick[] = {1, 13, 6, 8, 12, 15, 23, 2, 27, 6, 12, 24};
            polygon(tick, 6);
            break;
        }
        case XFU_SHELL_COPY: {
            NSBezierPath *back = [NSBezierPath bezierPathWithRect:NSMakeRect(2, 2, 17, 19)];
            NSBezierPath *front = [NSBezierPath bezierPathWithRect:NSMakeRect(9, 8, 17, 18)];
            [back setLineWidth:2];
            [front setLineWidth:2];
            [back stroke];
            [front stroke];
            break;
        }
        case XFU_SHELL_INFO:
            [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(1, 1, 26, 26)] fill];
            [[NSColor whiteColor] set];
            line(14, 13, 14, 21);
            line(14, 7.5, 14, 8);
            break;
        default: break;
    }
}

/* xxwidgets puts an icon left of the text whenever it updates a button; a
 * toolbar button keeps it above. No instance variables: object_setClass. */
@interface XFUToolbarButton : NSButton
@end
@implementation XFUToolbarButton
- (void)setImagePosition:(NSCellImagePosition)position
{
    (void)position;
    [super setImagePosition:NSImageAbove];
}
@end

/* A flat toolbar button: picture above the caption, a border under the mouse. */
static int decorate_button(const xfu_shell_button *entry)
{
    NSButton *button = (NSButton *)xxwidgets_widget_native_handle(entry->widget);
    xfu_shell_action action = entry->action;
    NSImage *image;
    if (![button isKindOfClass:[NSButton class]]) return 0;
    image = [NSImage imageWithSize:NSMakeSize(28, 28) flipped:YES drawingHandler:^BOOL(NSRect area) {
        (void)area;
        draw_icon(action);
        return YES;
    }];
    if (!image) return 0;
    if ([button class] == [NSButton class]) object_setClass(button, [XFUToolbarButton class]);
    [button setBezelStyle:(NSBezelStyle)2]; /* The push bezel that stretches; renamed in the macOS 14 SDK. */
    [button setShowsBorderOnlyWhileMouseInside:YES];
    [button setImage:image];
    [button setImagePosition:NSImageAbove];
    [button setImageScaling:NSImageScaleNone];
    return 1;
}

/* Lies over the member list and lets every click and drop through. */
@interface XFUHintField : NSTextField
@end
@implementation XFUHintField
- (NSView *)hitTest:(NSPoint)point
{
    (void)point;
    return nil;
}
@end

static const struct menu_command {
    const char *menu, *label;
    xfu_shell_action action;
} menu_commands[] = {{XXTR_NOOP("File"), XXTR_NOOP("Open archive..."), XFU_SHELL_OPEN},
                     {XXTR_NOOP("File"), NULL, XFU_SHELL_RECENT_FIRST}, /* The Open recent submenu. */
                     {XXTR_NOOP("File"), NULL, 0},
                     {XXTR_NOOP("File"), XXTR_NOOP("Extract archive..."), XFU_SHELL_EXTRACT},
                     {XXTR_NOOP("File"), XXTR_NOOP("Extract selected..."), XFU_SHELL_EXTRACT_SELECTED},
                     {XXTR_NOOP("File"), XXTR_NOOP("Test archive"), XFU_SHELL_TEST},
                     {XXTR_NOOP("File"), NULL, 0},
                     {XXTR_NOOP("File"), XXTR_NOOP("Show archive in Finder"), XFU_SHELL_REVEAL_ARCHIVE},
                     {XXTR_NOOP("File"), XXTR_NOOP("Show extracted files in Finder"), XFU_SHELL_REVEAL_OUTPUT},
                     {XXTR_NOOP("File"), NULL, 0},
                     {XXTR_NOOP("File"), XXTR_NOOP("Exit"), XFU_SHELL_QUIT},
                     {XXTR_NOOP("View"), XXTR_NOOP("Up one folder"), XFU_SHELL_UP},
                     {XXTR_NOOP("View"), XXTR_NOOP("Top folder"), XFU_SHELL_ROOT},
                     {XXTR_NOOP("View"), XXTR_NOOP("Refresh"), XFU_SHELL_REFRESH},
                     {XXTR_NOOP("View"), NULL, 0},
                     {XXTR_NOOP("View"), XXTR_NOOP("Select all files"), XFU_SHELL_SELECT_ALL},
                     {XXTR_NOOP("View"), XXTR_NOOP("Clear selection"), XFU_SHELL_SELECT_NONE},
                     {XXTR_NOOP("View"), NULL, 0},
                     {XXTR_NOOP("View"), XXTR_NOOP("Show all details"), XFU_SHELL_ADVANCED},
                     {XXTR_NOOP("View"), XXTR_NOOP("Operation log"), XFU_SHELL_LOG},
                     {XXTR_NOOP("View"), XXTR_NOOP("Clear log"), XFU_SHELL_CLEAR_LOG},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Information"), XFU_SHELL_INFO},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Copy path in archive"), XFU_SHELL_COPY},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Find password"), XFU_SHELL_GET_PASSWORD},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Keep damaged files"), XFU_SHELL_FORCE},
                     {XXTR_NOOP("Tools"), NULL, 0},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Cancel operation"), XFU_SHELL_CANCEL},
                     {XXTR_NOOP("Tools"), NULL, 0},
                     {XXTR_NOOP("Tools"), XXTR_NOOP("Options..."), XFU_SHELL_OPTIONS},
                     {XXTR_NOOP("Help"), XXTR_NOOP("Keyboard shortcuts..."), XFU_SHELL_SHORTCUTS},
                     {XXTR_NOOP("Help"), XXTR_NOOP("Supported file types..."), XFU_SHELL_FORMATS},
                     {XXTR_NOOP("Help"), NULL, 0},
                     {XXTR_NOOP("Help"), XXTR_NOOP("About XFileUnpacker..."), XFU_SHELL_ABOUT}};

static int command_enabled(const xfu_native_shell *shell, xfu_shell_action action)
{
    switch (action) {
        case XFU_SHELL_OPEN:
        case XFU_SHELL_REFRESH:
        case XFU_SHELL_OPTIONS:
        /* Modal, so they would hold up a running job's progress. */
        case XFU_SHELL_FORMATS:
        case XFU_SHELL_SHORTCUTS:
        case XFU_SHELL_ABOUT: return !shell->busy;
        case XFU_SHELL_UP:
        case XFU_SHELL_ROOT:
        case XFU_SHELL_SELECT_ALL:
        case XFU_SHELL_SELECT_NONE:
        case XFU_SHELL_GET_PASSWORD:
        case XFU_SHELL_EXTRACT:
        case XFU_SHELL_EXTRACT_SELECTED:
        case XFU_SHELL_TEST: return !shell->busy && shell->archive_enabled;
        case XFU_SHELL_CANCEL: return shell->busy;
        default: return 1;
    }
}

static xxwidgets_status set_menu(xfu_native_shell *shell)
{
    xxwidgets_menu_item items[SHELL_MENU_ITEMS];
    const char *submenus[SHELL_MENU_ITEMS] = {0};
    char *labels = (char *)malloc(XXWIDGETS_RECENT_FILES_LABELS_SIZE);
    xxwidgets_status status;
    size_t i, count = 0;
    if (!labels) return XXWIDGETS_OUT_OF_MEMORY;
    for (i = 0; i < sizeof(menu_commands) / sizeof(menu_commands[0]); ++i) {
        const struct menu_command *command = &menu_commands[i];
        if (command->action == XFU_SHELL_RECENT_FIRST) {
            size_t j, added = shell->recent ? xxwidgets_recent_files_menu_items(shell->recent, XXTR(command->menu), XFU_SHELL_RECENT_FIRST, XFU_SHELL_RECENT_CLEAR,
                                                                                items + count, XXWIDGETS_RECENT_FILES_MAX_LIMIT + 2, labels,
                                                                                XXWIDGETS_RECENT_FILES_LABELS_SIZE)
                                            : 0;
            for (j = 0; j < added; ++j, ++count) {
                submenus[count] = XXTR("Open recent");
                shell->actions[count] = items[count].action;
                if (shell->busy) items[count].enabled = 0;
            }
            continue;
        }
        items[count].menu = XXTR(command->menu);
        items[count].label = command->label ? XXTR(command->label) : NULL;
        items[count].action = command->action;
        items[count].enabled = command->label ? command_enabled(shell, command->action) : 0;
        shell->actions[count++] = command->action;
    }
    shell->action_count = count;
    status = xxwidgets_window_set_menu_ex(shell->window, items, count, submenus);
    free(labels);
    return status;
}

static NSString *key_text(unsigned int key)
{
    unichar character = 0;
    if (key >= 'A' && key <= 'Z') character = (unichar)(key + 32);
    else if (key > 32 && key < 127) character = (unichar)key;
    else if (key >= XXWIDGETS_KEY_F1 && key < XXWIDGETS_KEY_F1 + 24) character = (unichar)(NSF1FunctionKey + (key - XXWIDGETS_KEY_F1));
    else if (key == XXWIDGETS_KEY_ENTER) character = '\r';
    else if (key == XXWIDGETS_KEY_ESCAPE) character = 27;
    else if (key == XXWIDGETS_KEY_HOME) character = NSHomeFunctionKey;
    return character ? [NSString stringWithCharacters:&character length:1] : nil;
}

/* The library sees a key before the menu does, so these only show it. */
static void show_shortcuts(xfu_native_shell *shell, NSMenu *menu)
{
    for (NSMenuItem *item in [menu itemArray]) {
        size_t i;
        if ([item submenu]) {
            show_shortcuts(shell, [item submenu]);
            continue;
        }
        if ([item action] != NSSelectorFromString(@"menuActivated:") || [item tag] < 0 || (size_t)[item tag] >= shell->action_count) continue;
        for (i = 0; i < shell->shortcut_count; ++i) {
            NSEventModifierFlags flags = 0;
            NSString *key = key_text(shell->shortcuts[i].key);
            if (shell->shortcuts[i].action != shell->actions[[item tag]] || !key) continue;
            if (shell->shortcuts[i].modifiers & XXWIDGETS_MOD_META) flags |= NSEventModifierFlagCommand;
            if (shell->shortcuts[i].modifiers & XXWIDGETS_MOD_CTRL) flags |= NSEventModifierFlagControl;
            if (shell->shortcuts[i].modifiers & XXWIDGETS_MOD_ALT) flags |= NSEventModifierFlagOption;
            if (shell->shortcuts[i].modifiers & XXWIDGETS_MOD_SHIFT) flags |= NSEventModifierFlagShift;
            [item setKeyEquivalent:key];
            [item setKeyEquivalentModifierMask:flags];
            break;
        }
    }
}

static NSMenuItem *find_item(const xfu_native_shell *shell, NSMenu *menu, int action)
{
    for (NSMenuItem *item in [menu itemArray]) {
        if ([item submenu]) {
            NSMenuItem *found = find_item(shell, [item submenu], action);
            if (found) return found;
        } else if ([item action] == NSSelectorFromString(@"menuActivated:") && [item tag] >= 0 && (size_t)[item tag] < shell->action_count &&
                   shell->actions[[item tag]] == action)
            return item;
    }
    return nil;
}

static int action_checked(const xfu_native_shell *shell, int action)
{
    size_t i;
    for (i = 0; i < sizeof(shell->checked) / sizeof(shell->checked[0]); ++i)
        if (action && shell->checked[i] == action) return 1;
    return 0;
}

static void show_checks(const xfu_native_shell *shell)
{
    static const int actions[] = {XFU_SHELL_ADVANCED, XFU_SHELL_FORCE, XFU_SHELL_LOG};
    size_t i;
    for (i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i)
        [find_item(shell, [NSApp mainMenu], actions[i]) setState:action_checked(shell, actions[i]) ? NSControlStateValueOn : NSControlStateValueOff];
}

void xfu_native_shell_set_checked(xfu_native_shell *shell, xfu_shell_action action, int checked)
{
    size_t i;
    if (!shell || action_checked(shell, action) == !!checked) return;
    for (i = 0; i < sizeof(shell->checked) / sizeof(shell->checked[0]); ++i)
        if (shell->checked[i] == (checked ? 0 : (int)action)) {
            shell->checked[i] = checked ? (int)action : 0;
            break;
        }
    @autoreleasepool {
        if (!shell->menu_stale && [NSApp mainMenu] == shell->decorated) show_checks(shell);
    }
}

int xfu_native_shell_reveal(const char *path)
{
    @autoreleasepool {
        NSString *file = path && path[0] ? [NSString stringWithUTF8String:path] : nil;
        if (!file || ![[NSFileManager defaultManager] fileExistsAtPath:file]) return 0;
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:file]]];
        return 1;
    }
}

void xfu_native_shell_set_hint(xfu_native_shell *shell, xxwidgets_widget *browser, const char *text)
{
    @autoreleasepool {
        NSTableView *table = (NSTableView *)xxwidgets_widget_native_handle(browser);
        NSScrollView *scroll;
        NSString *message;
        NSRect area;
        if (!shell || ![table isKindOfClass:[NSTableView class]] || !(scroll = [table enclosingScrollView])) return;
        message = text ? [NSString stringWithUTF8String:text] : nil;
        if (!message) {
            [shell->hint setHidden:YES];
            return;
        }
        if (!shell->hint) {
            XFUHintField *hint = [[[XFUHintField alloc] initWithFrame:NSZeroRect] autorelease];
            [hint setEditable:NO];
            [hint setSelectable:NO];
            [hint setBezeled:NO];
            [hint setDrawsBackground:NO];
            [hint setAlignment:NSTextAlignmentCenter];
            [hint setFont:[NSFont systemFontOfSize:15]];
            [hint setTextColor:[NSColor secondaryLabelColor]];
            [hint setMaximumNumberOfLines:0];
            [hint setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin | NSViewMaxYMargin];
            [scroll addSubview:hint];
            shell->hint = hint;
        }
        area = [scroll bounds];
        [shell->hint setStringValue:message];
        [shell->hint setFrame:NSMakeRect(0, floor((NSHeight(area) - 70) / 2), NSWidth(area), 70)];
        [shell->hint setHidden:NO];
    }
}

static void append_key(NSMutableString *text, unsigned int key, unsigned int modifiers)
{
    if (modifiers & XXWIDGETS_MOD_CTRL) [text appendString:@"Control+"];
    if (modifiers & XXWIDGETS_MOD_ALT) [text appendString:@"Option+"];
    if (modifiers & XXWIDGETS_MOD_SHIFT) [text appendString:@"Shift+"];
    if (modifiers & XXWIDGETS_MOD_META) [text appendString:@"Command+"];
    if (key >= XXWIDGETS_KEY_F1 && key < XXWIDGETS_KEY_F1 + 24) [text appendFormat:@"F%u", key - XXWIDGETS_KEY_F1 + 1];
    else if (key == XXWIDGETS_KEY_ENTER) [text appendString:@"Return"];
    else if (key == XXWIDGETS_KEY_ESCAPE) [text appendString:@"Esc"];
    else if (key == XXWIDGETS_KEY_HOME) [text appendString:@"Home"];
    else [text appendFormat:@"%C", (unichar)key];
}

char *xfu_native_shell_shortcuts_text(const xfu_native_shell *shell)
{
    @autoreleasepool {
        NSMutableString *text = [NSMutableString string];
        size_t i, j;
        if (!shell) return NULL;
        for (i = 0; i < sizeof(menu_commands) / sizeof(menu_commands[0]); ++i)
            for (j = 0; menu_commands[i].label && j < shell->shortcut_count; ++j) {
                NSString *label;
                if (shell->shortcuts[j].action != (int)menu_commands[i].action || !key_text(shell->shortcuts[j].key)) continue;
                label = [[NSString stringWithUTF8String:XXTR(menu_commands[i].label)] stringByReplacingOccurrencesOfString:@"..." withString:@""];
                label = [label stringByReplacingOccurrencesOfString:@"\u2026" withString:@""];
                [text appendFormat:@"%@:  ", label];
                append_key(text, shell->shortcuts[j].key, shell->shortcuts[j].modifiers);
                [text appendString:@"\n"];
                break;
            }
        return strdup([text UTF8String]);
    }
}

/* On a locked screen no window becomes main, and its menu bar is not put up. */
static void smoke_become_main(xfu_native_shell *shell)
{
    NSWindow *window = (NSWindow *)xxwidgets_widget_native_handle(shell->window);
    if (![window isMainWindow] && !find_item(shell, [NSApp mainMenu], XFU_SHELL_OPEN))
        [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidBecomeMainNotification object:window];
    xfu_native_shell_sync(shell);
}

int xfu_native_shell_smoke_on_top(xxwidgets_widget *window)
{
    return [(NSWindow *)xxwidgets_widget_native_handle(window) level] == NSFloatingWindowLevel;
}

int xfu_native_shell_smoke_has_menu(xfu_native_shell *shell, const char *title)
{
    @autoreleasepool {
        smoke_become_main(shell);
        return [[NSApp mainMenu] indexOfItemWithTitle:[NSString stringWithUTF8String:title]] >= 0;
    }
}

int xfu_native_shell_smoke_cut(xxwidgets_widget *widget)
{
    @autoreleasepool {
        NSView *view = (NSView *)xxwidgets_widget_native_handle(widget);
        CGFloat missing;
        if (![view isKindOfClass:[NSControl class]]) return 0;
        missing = [[(NSControl *)view cell] cellSize].width - NSWidth([view frame]);
        return missing > 1 ? (int)ceil(missing) : 0;
    }
}

int xfu_native_shell_smoke_heading(xxwidgets_widget *members, int column, const char *title)
{
    @autoreleasepool {
        NSView *view = (NSView *)xxwidgets_widget_native_handle(members);
        NSArray *columns = [view isKindOfClass:[NSTableView class]] ? [(NSTableView *)view tableColumns] : nil;
        return column >= 0 && (NSUInteger)column < [columns count] &&
               [[[[columns objectAtIndex:(NSUInteger)column] headerCell] stringValue] isEqualToString:[NSString stringWithUTF8String:title]];
    }
}

int xfu_native_shell_smoke_checked(xfu_native_shell *shell, int action)
{
    @autoreleasepool {
        NSMenuItem *item;
        smoke_become_main(shell);
        item = find_item(shell, [NSApp mainMenu], action);
        return item ? [item state] == NSControlStateValueOn : -1;
    }
}

int xfu_native_shell_smoke_hint(const xfu_native_shell *shell)
{
    return shell && shell->hint && ![shell->hint isHidden] && [[shell->hint stringValue] length] > 0;
}

void xfu_native_shell_sync(xfu_native_shell *shell)
{
    if (!shell) return;
    @autoreleasepool {
        if (shell->menu_stale && set_menu(shell) == XXWIDGETS_OK) {
            shell->menu_stale = 0;
            shell->decorated = nil;
        }
        /* The window's menu is the main menu only while the window is main. */
        if (!shell->menu_stale && [NSApp mainMenu] != shell->decorated && find_item(shell, [NSApp mainMenu], XFU_SHELL_OPEN)) {
            show_shortcuts(shell, [NSApp mainMenu]);
            show_checks(shell);
            shell->decorated = [NSApp mainMenu];
        }
    }
}

int xfu_native_shell_attach(xxwidgets_widget *window, const xfu_shell_button *buttons, size_t count, xfu_shell_callback callback, void *user,
                            xfu_native_shell **out_shell)
{
    xfu_native_shell *shell;
    size_t i;
    if (!window || !buttons || count > 8 || !callback || !out_shell) return 0;
    *out_shell = NULL;
    shell = (xfu_native_shell *)calloc(1, sizeof(*shell));
    if (!shell) return 0;
    shell->window = window;
    shell->callback = callback;
    shell->user = user;
    shell->archive_enabled = 1;
    @autoreleasepool {
        for (i = 0; i < count; ++i)
            if (!decorate_button(&buttons[i])) {
                free(shell);
                return 0;
            }
    }
    if (set_menu(shell) != XXWIDGETS_OK || xxwidgets_window_set_accept_file_drops(window, 1) != XXWIDGETS_OK) {
        free(shell);
        return 0;
    }
    *out_shell = shell;
    return 1;
}

void xfu_native_shell_set_busy(xfu_native_shell *shell, int busy)
{
    if (!shell || shell->busy == !!busy) return;
    shell->busy = !!busy;
    shell->menu_stale = 1;
    xfu_native_shell_sync(shell);
}

void xfu_native_shell_set_archive_enabled(xfu_native_shell *shell, int enabled)
{
    if (!shell || shell->archive_enabled == !!enabled) return;
    shell->archive_enabled = !!enabled;
    shell->menu_stale = 1;
    xfu_native_shell_sync(shell);
}

void xfu_native_shell_set_recent(xfu_native_shell *shell, const xxwidgets_recent_files *recent)
{
    if (!shell) return;
    shell->recent = recent;
    shell->menu_stale = 1;
    xfu_native_shell_sync(shell);
}

void xfu_native_shell_set_shortcuts(xfu_native_shell *shell, const xxwidgets_shortcut *shortcuts, size_t count)
{
    size_t i;
    if (!shell) return;
    shell->shortcut_count = 0;
    for (i = 0; i < count && shell->shortcut_count < SHELL_SHORTCUTS; ++i) {
        unsigned int key = 0, modifiers = 0;
        if (xxwidgets_shortcut_parse(shortcuts[i].sequence, &key, &modifiers) != XXWIDGETS_OK || !key) continue;
        shell->shortcuts[shell->shortcut_count].action = shortcuts[i].action;
        shell->shortcuts[shell->shortcut_count].key = key;
        shell->shortcuts[shell->shortcut_count++].modifiers = modifiers;
    }
    shell->menu_stale = 1;
    xfu_native_shell_sync(shell);
}

size_t xfu_native_shell_archive_menu_items(const xfu_native_shell *shell, xxwidgets_widget *browser, int busy, const char **items, xfu_shell_action *actions)
{
    static char labels[XFU_SHELL_ARCHIVE_MENU_MAX][256]; /* The items until the next call; one menu shows at a time. */
    xxwidgets_archive_browser_entry entry;
    const char *archive, *directory;
    size_t source, count = 0;
    int selected, have_archive, inside_folder;
    memset(&entry, 0, sizeof(entry));
    selected = xxwidgets_archivebrowser_get_selection(browser, &source, &entry) == XXWIDGETS_OK && entry.path;
    archive = xxwidgets_archivebrowser_archive(browser);
    directory = xxwidgets_archivebrowser_directory(browser);
    have_archive = archive && archive[0] && shell->archive_enabled;
    inside_folder = directory && directory[0];
/* "~" shows an item disabled, "-" is a separator (xxwidgets_popup_menu). */
#define ITEM(command, label, enabled)                                                                      \
    do {                                                                                                   \
        actions[count] = (command);                                                                        \
        snprintf(labels[count], sizeof(labels[count]), "%s%s", (enabled) ? "" : "~", XXTR(label));         \
        items[count] = labels[count];                                                                      \
        ++count;                                                                                           \
    } while (0)
#define SEPARATOR()              \
    do {                         \
        actions[count] = 0;      \
        items[count++] = "-";    \
    } while (0)
    if (selected && entry.is_directory) ITEM(XFU_SHELL_ENTER_FOLDER, XXTR_NOOP("Open folder"), !busy);
    else if (selected) ITEM(XFU_SHELL_INFO, XXTR_NOOP("Information"), 1);
    else ITEM(XFU_SHELL_OPEN, XXTR_NOOP("Open archive..."), !busy);
    SEPARATOR();
    ITEM(XFU_SHELL_EXTRACT, XXTR_NOOP("Extract entire archive..."), have_archive && !busy);
    ITEM(XFU_SHELL_EXTRACT_SELECTED, XXTR_NOOP("Extract only selected..."), have_archive && !busy && xxwidgets_archivebrowser_selection_count(browser) > 0);
    ITEM(XFU_SHELL_TEST, XXTR_NOOP("Test archive"), have_archive && !busy);
    SEPARATOR();
    if (selected) ITEM(XFU_SHELL_COPY, XXTR_NOOP("Copy path in archive"), 1);
    if (selected && entry.is_directory) ITEM(XFU_SHELL_INFO, XXTR_NOOP("Information"), have_archive);
    if (!selected) ITEM(XFU_SHELL_INFO, XXTR_NOOP("Archive information"), have_archive);
    SEPARATOR();
    ITEM(XFU_SHELL_UP, XXTR_NOOP("Up one folder"), inside_folder && !busy);
    ITEM(XFU_SHELL_ROOT, XXTR_NOOP("Top folder"), inside_folder && !busy);
    ITEM(XFU_SHELL_REFRESH, XXTR_NOOP("Refresh"), have_archive && !busy);
#undef ITEM
#undef SEPARATOR
    return count;
}

int xfu_native_shell_archive_menu(xfu_native_shell *shell, xxwidgets_widget *browser, int x, int y, int busy)
{
    const char *items[XFU_SHELL_ARCHIVE_MENU_MAX];
    xfu_shell_action actions[XFU_SHELL_ARCHIVE_MENU_MAX];
    size_t count;
    int chosen = -1;
    if (!shell || !browser) return 0;
    count = xfu_native_shell_archive_menu_items(shell, browser, busy, items, actions);
    if (xxwidgets_popup_menu(browser, x, y, items, count, &chosen) != XXWIDGETS_OK) return 0;
    if (chosen >= 0 && (size_t)chosen < count && actions[chosen]) shell->callback(shell->user, actions[chosen], NULL);
    return 1;
}

void xfu_native_shell_set_on_top(xxwidgets_widget *window, int on_top)
{
    [(NSWindow *)xxwidgets_widget_native_handle(window) setLevel:on_top ? NSFloatingWindowLevel : NSNormalWindowLevel];
}

void xfu_native_shell_information(xxwidgets_widget *window, const char *text)
{
    (void)xxwidgets_text_dialog(window, XXTR("XFileUnpacker - Information"), text);
}

void xfu_native_shell_fit_columns(xfu_native_shell *shell, xxwidgets_widget *browser)
{
    @autoreleasepool {
        NSTableView *table = (NSTableView *)xxwidgets_widget_native_handle(browser);
        CGFloat width, others = 0, name;
        NSUInteger columns, i;
        if (!shell || ![table isKindOfClass:[NSTableView class]] || ![table enclosingScrollView]) return;
        width = [[table enclosingScrollView] contentSize].width;
        columns = [[table tableColumns] count];
        if (!columns || (width == shell->fitted_width && columns == shell->fitted_columns)) return;
        shell->fitted_width = width;
        shell->fitted_columns = columns;
        name = NSWidth([table rectOfColumn:0]);
        for (i = 1; i < columns; ++i) others += NSWidth([table rectOfColumn:(NSInteger)i]);
        width -= others + 1;
        /* rectOfColumn includes the spacing the column's own width leaves out. */
        name -= [[[table tableColumns] objectAtIndex:0] width];
        [[[table tableColumns] objectAtIndex:0] setWidth:MAX(200, floor(width - name))];
    }
}

int xfu_native_shell_open_window(const char *path)
{
    @autoreleasepool {
        NSString *bundle = [[NSBundle mainBundle] bundlePath], *file = [NSString stringWithUTF8String:path];
        NSTask *task;
        if (!file || ![bundle hasSuffix:@".app"]) return 0;
        task = [[[NSTask alloc] init] autorelease];
        [task setExecutableURL:[NSURL fileURLWithPath:@"/usr/bin/open"]];
        [task setArguments:@[@"-n", @"-a", bundle, @"--args", @"--", file]];
        return [task launchAndReturnError:NULL] ? 1 : 0;
    }
}

char *xfu_native_shell_shortcuts_path(void)
{
    @autoreleasepool {
        NSString *folder = [[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent];
        const char *path = [[folder stringByAppendingPathComponent:@"shortcuts.ini"] fileSystemRepresentation];
        return path ? strdup(path) : NULL;
    }
}

int xfu_native_shell_smoke_menu(xfu_native_shell *shell, int action, int choose)
{
    @autoreleasepool {
        NSMenuItem *item;
        smoke_become_main(shell);
        item = find_item(shell, [NSApp mainMenu], action);
        if (!item) return -1;
        [[item menu] update]; /* Validates, as opening the menu does. */
        if (![item isEnabled]) return 0;
        if (choose) [[item menu] performActionForItemAtIndex:[[item menu] indexOfItem:item]];
        return 1;
    }
}

void xfu_native_shell_smoke_key(xfu_native_shell *shell, const char *key, int command, int shift)
{
    @autoreleasepool {
        NSWindow *window = (NSWindow *)xxwidgets_widget_native_handle(shell->window);
        NSString *text = [NSString stringWithUTF8String:key];
        NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                          location:NSZeroPoint
                                     modifierFlags:(command ? NSEventModifierFlagCommand : 0) | (shift ? NSEventModifierFlagShift : 0)
                                         timestamp:[[NSProcessInfo processInfo] systemUptime]
                                      windowNumber:[window windowNumber]
                                           context:nil
                                        characters:text
                       charactersIgnoringModifiers:text
                                         isARepeat:NO
                                           keyCode:0];
        [NSApp postEvent:event atStart:NO];
    }
}

void xfu_native_shell_destroy(xfu_native_shell *shell)
{
    free(shell);
}
