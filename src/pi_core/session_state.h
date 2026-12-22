#ifndef PI_SESSION_STATE_H
#define PI_SESSION_STATE_H

#include <glib.h>
#include <json-glib/json-glib.h>

typedef enum {
    PI_AGENT_IDLE = 0,
    PI_AGENT_RUNNING,
    PI_AGENT_SETTLED
} PiAgentStatus;

typedef struct PiSessionState PiSessionState;

PiSessionState *pi_session_state_new(void);
void pi_session_state_free(PiSessionState *s);

/* Apply response data from get_state. */
void pi_session_state_update_state_data(PiSessionState *s, JsonNode *data);

/* Apply one non-response event record. */
void pi_session_state_handle_event(PiSessionState *s, JsonObject *record);

void pi_session_state_note_command_error(PiSessionState *s, const char *command,
                                         const char *error);

PiAgentStatus pi_session_state_status(const PiSessionState *s);
const char *pi_session_state_status_name(const PiSessionState *s);
gboolean pi_session_state_is_streaming(const PiSessionState *s);
gboolean pi_session_state_is_compacting(const PiSessionState *s);
gboolean pi_session_state_aborted(const PiSessionState *s);
const char *pi_session_state_model_id(const PiSessionState *s);
const char *pi_session_state_provider(const PiSessionState *s);
const char *pi_session_state_session_file(const PiSessionState *s);
const char *pi_session_state_session_id(const PiSessionState *s);
const char *pi_session_state_session_name(const PiSessionState *s);
const char *pi_session_state_thinking_level(const PiSessionState *s);
const char *pi_session_state_last_error(const PiSessionState *s);
const char *pi_session_state_stream_text(const PiSessionState *s);
const char *pi_session_state_stream_thinking(const PiSessionState *s);
gint64 pi_session_state_message_count(const PiSessionState *s);
gint64 pi_session_state_pending_message_count(const PiSessionState *s);
guint pi_session_state_steering_count(const PiSessionState *s);
guint pi_session_state_follow_up_count(const PiSessionState *s);
gboolean pi_session_state_auto_compaction(const PiSessionState *s);
gboolean pi_session_state_auto_retry(const PiSessionState *s);

#endif
