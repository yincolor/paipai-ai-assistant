#ifndef ADA_SESSION_HISTORY_H
#define ADA_SESSION_HISTORY_H

#include <glib.h>

typedef enum {
    HISTORY_USER = 0,
    HISTORY_ASSISTANT,
    HISTORY_TOOL
} HistoryKind;

/* Phase of a tool bubble: running vs. finished result. */
typedef enum {
    TOOL_PHASE_RUN = 0,
    TOOL_PHASE_RESULT,
    TOOL_PHASE_RESULT_ERROR
} ToolPhase;

typedef struct {
    HistoryKind kind;
    char *text;
    char *thinking;
    ToolPhase tool_phase; /* valid when kind == HISTORY_TOOL */
} HistoryItem;

void history_item_free(gpointer data);

typedef struct AdaHistoryCursor AdaHistoryCursor;

/* Opens a Pi session JSONL file for read-only reverse traversal. Returns NULL
 * when the file cannot be opened. */
AdaHistoryCursor *ada_history_cursor_new(const char *path);
void ada_history_cursor_free(AdaHistoryCursor *cur);

/* Reads up to max_items displayable messages immediately older than the
 * cursor position. Returned array owns HistoryItem* in chronological order
 * (oldest -> newest), ready to append/prepend to the chat view. */
GPtrArray *ada_history_cursor_load(AdaHistoryCursor *cur, guint max_items);

gboolean ada_history_cursor_eof(const AdaHistoryCursor *cur);

#endif
