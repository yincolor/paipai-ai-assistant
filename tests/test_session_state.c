#include "pi_core/session_state.h"

#include "pi_core/json_util.h"
#include <string.h>

static void feed(PiSessionState *s, const char *json)
{
    JsonParser *p = json_parser_new();
    GError *err = NULL;
    g_assert_true(json_parser_load_from_data(p, json, -1, &err));
    g_clear_error(&err);
    JsonNode *root = json_parser_get_root(p);
    g_assert_cmpint(JSON_NODE_TYPE(root), ==, JSON_NODE_OBJECT);
    pi_session_state_handle_event(s, json_node_get_object(root));
    g_object_unref(p);
}

static void test_state_machine(void)
{
    PiSessionState *s = pi_session_state_new();
    g_assert_cmpstr(pi_session_state_status_name(s), ==, "idle");

    feed(s, "{\"type\":\"agent_start\"}");
    g_assert_cmpint(pi_session_state_status(s), ==, PI_AGENT_RUNNING);
    g_assert_cmpstr(pi_session_state_status_name(s), ==, "running");

    /* agent_end alone does not settle; retries/compaction/follow-ups may follow. */
    feed(s, "{\"type\":\"agent_end\",\"messages\":[],\"willRetry\":true}");
    g_assert_cmpint(pi_session_state_status(s), ==, PI_AGENT_RUNNING);

    feed(s, "{\"type\":\"agent_settled\",\"aborted\":true}");
    g_assert_cmpint(pi_session_state_status(s), ==, PI_AGENT_SETTLED);
    g_assert_cmpstr(pi_session_state_status_name(s), ==, "settled");
    g_assert_true(pi_session_state_aborted(s));

    feed(s, "{\"type\":\"agent_start\"}");
    g_assert_false(pi_session_state_aborted(s));
    pi_session_state_free(s);
}

static void test_state_data(void)
{
    PiSessionState *s = pi_session_state_new();
    JsonParser *p = json_parser_new();
    g_assert_true(json_parser_load_from_data(p,
        "{\"model\":{\"id\":\"fake-model-a\",\"provider\":\"fake\"},"
        "\"thinkingLevel\":\"high\",\"isStreaming\":true,\"isCompacting\":false,"
        "\"sessionFile\":\"/tmp/s.jsonl\",\"sessionId\":\"abc\","
        "\"sessionName\":\"work\",\"autoCompactionEnabled\":false,"
        "\"autoRetryEnabled\":true,\"messageCount\":5,\"pendingMessageCount\":1}",
        -1, NULL));
    pi_session_state_update_state_data(s, json_parser_get_root(p));
    g_object_unref(p);

    g_assert_cmpstr(pi_session_state_model_id(s), ==, "fake-model-a");
    g_assert_cmpstr(pi_session_state_provider(s), ==, "fake");
    g_assert_cmpstr(pi_session_state_thinking_level(s), ==, "high");
    g_assert_cmpstr(pi_session_state_session_file(s), ==, "/tmp/s.jsonl");
    g_assert_cmpstr(pi_session_state_session_id(s), ==, "abc");
    g_assert_cmpstr(pi_session_state_session_name(s), ==, "work");
    g_assert_false(pi_session_state_auto_compaction(s));
    g_assert_true(pi_session_state_auto_retry(s));
    g_assert_cmpint(pi_session_state_message_count(s), ==, 5);
    g_assert_cmpint(pi_session_state_pending_message_count(s), ==, 1);
    g_assert_cmpint(pi_session_state_status(s), ==, PI_AGENT_RUNNING);
    pi_session_state_free(s);
}

static void test_streaming_text_thinking(void)
{
    PiSessionState *s = pi_session_state_new();
    feed(s, "{\"type\":\"message_start\",\"message\":{\"role\":\"assistant\","
            "\"content\":[]}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"thinking_start\",\"contentIndex\":0}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"thinking_delta\",\"contentIndex\":0,\"delta\":\"hmm \"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"thinking_delta\",\"contentIndex\":0,\"delta\":\"ok\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"thinking_end\",\"contentIndex\":0,\"content\":\"hmm ok\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_start\",\"contentIndex\":1}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_delta\",\"contentIndex\":1,\"delta\":\"Hel\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_delta\",\"contentIndex\":1,\"delta\":\"lo\"}}");
    g_assert_cmpstr(pi_session_state_stream_text(s), ==, "Hello");
    g_assert_cmpstr(pi_session_state_stream_thinking(s), ==, "hmm ok");

    /* Multiple text blocks in one message are ordered by contentIndex. */
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_start\",\"contentIndex\":0}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_delta\",\"contentIndex\":0,\"delta\":\"A\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_start\",\"contentIndex\":1}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"text_delta\",\"contentIndex\":1,\"delta\":\"B\"}}");
    g_assert_cmpstr(pi_session_state_stream_text(s), ==, "AB");

    /* message_end is authoritative and replaces reconstructed text. */
    feed(s, "{\"type\":\"message_end\",\"message\":{\"role\":\"assistant\","
            "\"content\":[{\"type\":\"thinking\",\"thinking\":\"final think\"},"
            "{\"type\":\"text\",\"text\":\"Final answer\"}],"
            "\"stopReason\":\"stop\"}}");
    g_assert_cmpstr(pi_session_state_stream_text(s), ==, "Final answer");
    g_assert_cmpstr(pi_session_state_stream_thinking(s), ==, "final think");
    pi_session_state_free(s);
}

static void test_toolcall_and_errors(void)
{
    PiSessionState *s = pi_session_state_new();
    feed(s, "{\"type\":\"agent_start\"}");
    feed(s, "{\"type\":\"message_start\",\"message\":{\"role\":\"assistant\","
            "\"content\":[]}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"toolcall_start\",\"contentIndex\":0,\"id\":\"call_1\","
            "\"toolName\":\"bash\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"toolcall_delta\",\"contentIndex\":0,"
            "\"delta\":\"{\\\"command\\\":\\\"ls\\\"}\"}}");
    feed(s, "{\"type\":\"message_update\",\"assistantMessageEvent\":"
            "{\"type\":\"toolcall_end\",\"contentIndex\":0}}");
    feed(s, "{\"type\":\"tool_execution_end\",\"toolCallId\":\"call_1\","
            "\"toolName\":\"bash\",\"result\":{},\"isError\":true}");
    g_assert_nonnull(pi_session_state_last_error(s));
    g_assert_nonnull(strstr(pi_session_state_last_error(s), "bash"));

    feed(s, "{\"type\":\"auto_retry_start\",\"attempt\":1,\"maxAttempts\":3,"
            "\"delayMs\":2000,\"errorMessage\":\"529 overloaded\"}");
    g_assert_cmpstr(pi_session_state_last_error(s), ==, "529 overloaded");
    feed(s, "{\"type\":\"auto_retry_end\",\"success\":false,"
            "\"finalError\":\"still overloaded\"}");
    g_assert_cmpstr(pi_session_state_last_error(s), ==, "still overloaded");

    feed(s, "{\"type\":\"compaction_start\",\"reason\":\"threshold\"}");
    g_assert_true(pi_session_state_is_compacting(s));
    feed(s, "{\"type\":\"compaction_end\",\"reason\":\"threshold\","
            "\"aborted\":false,\"errorMessage\":\"compaction failed\"}");
    g_assert_false(pi_session_state_is_compacting(s));
    g_assert_cmpstr(pi_session_state_last_error(s), ==, "compaction failed");

    feed(s, "{\"type\":\"extension_error\",\"extensionPath\":\"/x.ts\","
            "\"event\":\"tool_call\",\"error\":\"boom\"}");
    g_assert_cmpstr(pi_session_state_last_error(s), ==, "boom");

    feed(s, "{\"type\":\"queue_update\",\"steering\":[\"a\",\"b\"],"
            "\"followUp\":[\"c\"]}");
    g_assert_cmpuint(pi_session_state_steering_count(s), ==, 2);
    g_assert_cmpuint(pi_session_state_follow_up_count(s), ==, 1);

    feed(s, "{\"type\":\"thinking_level_changed\",\"level\":\"high\"}");
    g_assert_cmpstr(pi_session_state_thinking_level(s), ==, "high");
    feed(s, "{\"type\":\"session_info_changed\",\"name\":\"renamed\"}");
    g_assert_cmpstr(pi_session_state_session_name(s), ==, "renamed");
    feed(s, "{\"type\":\"session_info_changed\"}");
    g_assert_null(pi_session_state_session_name(s));

    pi_session_state_note_command_error(s, "set_model", "Model not found");
    g_assert_nonnull(strstr(pi_session_state_last_error(s), "set_model"));
    pi_session_state_free(s);
}

int main(void)
{
    test_state_machine();
    test_state_data();
    test_streaming_text_thinking();
    test_toolcall_and_errors();
    g_print("test_session_state: OK\n");
    return 0;
}
