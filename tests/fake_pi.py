#!/usr/bin/env python3
import argparse
import json
import os
import sys
import time


def emit(obj):
    sys.stdout.write(json.dumps(obj, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def respond(req_id, command, success=True, data=None, error=None):
    obj = {"type": "response", "id": req_id, "command": command, "success": success}
    if error is not None:
        obj["error"] = error
    if data is not None:
        obj["data"] = data
    emit(obj)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--delay-ms", type=int, default=2)
    parser.add_argument("--session", default="/tmp/fake-pi-session.jsonl")
    args, unknown = parser.parse_known_args()
    session_file = args.session
    fork_source = None
    if "--fork" in unknown:
        try:
            fork_source = unknown[unknown.index("--fork") + 1]
        except IndexError:
            fork_source = None
    if fork_source:
        session_file = fork_source + ".fork.jsonl"
        try:
            with open(session_file, "w", encoding="utf-8") as fh:
                fh.write(json.dumps({"type": "session", "version": 3,
                                     "id": "fake-fork", "cwd": "/tmp"}) + "\n")
        except OSError:
            pass
    hold_mode = False
    steering = []
    follow_up = []
    model = {"id": "fake-model", "provider": "fake"}
    thinking_level = "high"
    auto_compaction = True
    auto_retry = True
    tool_counter = 0

    def emit_normal_reply(msg):
        reply = "Echo: " + msg
        emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
        emit({"type": "message_update",
              "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
        half = len(reply) // 2
        for chunk in (reply[:max(1, half)], reply[max(1, half):]):
            emit({"type": "message_update",
                  "assistantMessageEvent": {"type": "text_delta", "delta": chunk}})
            time.sleep(max(0, args.delay_ms) / 1000.0)
        emit({"type": "message_update",
              "assistantMessageEvent": {"type": "text_end", "content": reply}})
        emit({"type": "message_end",
              "message": {"role": "assistant",
                          "content": [{"type": "text", "text": reply}],
                          "stopReason": "stop"}})

    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        try:
            req = json.loads(raw)
        except Exception as exc:
            respond(None, "parse", False, error=str(exc))
            continue
        rid = req.get("id")
        typ = req.get("type")
        if typ == "extension_ui_response":
            # Dialog responses are fire-and-forget on the RPC stream.
            continue
        elif typ == "get_state":
            respond(rid, typ, True, {
                "model": model,
                "thinkingLevel": thinking_level,
                "isStreaming": hold_mode,
                "isCompacting": False,
                "sessionFile": session_file,
                "sessionId": "fake-session",
                "sessionName": None,
                "messageCount": 0,
                "autoCompactionEnabled": auto_compaction,
                "autoRetryEnabled": auto_retry,
            })
        elif typ == "get_available_models":
            respond(rid, typ, True, {"models": [
                {"id": "fake-model", "provider": "fake", "name": "Fake Model"},
                {"id": "other-model", "provider": "other", "name": "Other Model"},
            ]})
        elif typ == "get_available_thinking_levels":
            respond(rid, typ, True, {"levels": ["off", "low", "high"]})
        elif typ == "get_session_stats":
            ctx_tokens = 42000
            ctx_window = 100000
            try:
                env_tokens = int(os.environ.get("FAKE_PI_CONTEXT_TOKENS", "0"))
                env_window = int(os.environ.get("FAKE_PI_CONTEXT_WINDOW", "0"))
                if env_tokens > 0 and env_window > 0:
                    ctx_tokens = env_tokens
                    ctx_window = env_window
            except ValueError:
                pass
            respond(rid, typ, True, {
                "tokens": {"total": 1234, "input": 1000, "output": 234},
                "cost": 0.0123,
                "contextUsage": {
                    "tokens": ctx_tokens,
                    "contextWindow": ctx_window,
                    "percent": 100.0 * ctx_tokens / ctx_window,
                },
            })
        elif typ == "get_commands":
            respond(rid, typ, True, {"commands": [
                {"name": "help"}, {"name": "model"}, {"name": "clear"}
            ]})
        elif typ == "set_model":
            model = {"id": req.get("modelId", model["id"]),
                     "provider": req.get("provider", model["provider"])}
            respond(rid, typ, True, {})
        elif typ == "set_thinking_level":
            thinking_level = req.get("level", thinking_level)
            respond(rid, typ, True, {})
            emit({"type": "thinking_level_changed", "level": thinking_level})
        elif typ == "set_auto_compaction":
            auto_compaction = bool(req.get("enabled", True))
            respond(rid, typ, True, {})
        elif typ == "set_auto_retry":
            auto_retry = bool(req.get("enabled", True))
            respond(rid, typ, True, {})
        elif typ == "prompt":
            msg = req.get("message", "")
            behavior = req.get("streamingBehavior")
            if msg.startswith("fail:"):
                respond(rid, typ, False, error="fake prompt failure")
                continue
            if hold_mode:
                if behavior in ("steer", "followUp"):
                    if behavior == "steer":
                        steering.append(msg)
                    else:
                        follow_up.append(msg)
                    respond(rid, typ, True, {"disposition": "queued"})
                    emit({"type": "queue_update", "steering": steering,
                          "followUp": follow_up})
                else:
                    respond(rid, typ, False,
                            error="Agent is streaming; specify streamingBehavior")
                continue
            respond(rid, typ, True, {"disposition": "started"})
            emit({"type": "agent_start"})
            emit({"type": "message_start", "message": {"role": "user", "content": msg}})
            emit({"type": "message_end", "message": {"role": "user", "content": msg}})
            if msg.startswith("ext"):
                if msg == "ext":
                    emit({"type": "extension_ui_request", "id": "n1",
                          "method": "notify", "message": "Fake notify",
                          "notifyType": "info"})
                    emit({"type": "extension_ui_request", "id": "s1",
                          "method": "setStatus", "statusKey": "fake-ext",
                          "statusText": "\u001b[32mExtension status\u001b[0m"})
                    emit({"type": "extension_ui_request", "id": "w1",
                          "method": "setWidget", "widgetKey": "fake-ext",
                          "widgetLines": ["\u001b[1mWidget line 1\u001b[0m", "Widget line 2"],
                          "widgetPlacement": "aboveEditor"})
                elif msg == "ext-dialog":
                    emit({"type": "extension_ui_request", "id": "dlg-1",
                          "method": "confirm", "title": "Extension confirm",
                          "message": "Proceed?"})
                elif msg == "ext-timeout":
                    emit({"type": "extension_ui_request", "id": "dlg-timeout",
                          "method": "select", "title": "Timeout select",
                          "message": "Pick one", "options": ["A", "B"],
                          "timeout": 120})
                emit_normal_reply(msg)
            elif msg.startswith("hold"):
                emit({"type": "message_start",
                      "message": {"role": "assistant", "content": []}})
                emit({"type": "message_update",
                      "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
                emit({"type": "message_update",
                      "assistantMessageEvent": {"type": "text_delta", "delta": "holding"}})
                hold_mode = True
                # Deliberately do not emit agent_settled until abort/clear.
                continue
            elif msg.startswith("tool-error:") or msg.startswith("tool:"):
                is_err = msg.startswith("tool-error:")
                cmd = msg.split(":", 1)[1].strip()
                tool_counter += 1
                cid = "call_%d" % tool_counter
                emit({"type": "message_start",
                      "message": {"role": "assistant", "content": []}})
                emit({"type": "tool_execution_start", "toolCallId": cid,
                      "toolName": "bash", "args": {"command": cmd}})
                emit({"type": "tool_execution_end", "toolCallId": cid,
                      "toolName": "bash", "isError": is_err,
                      "durationMs": 5 if is_err else 12,
                      "result": {"content": [{"type": "text",
                                              "text": "tool error output" if is_err else "tool output"}]}})
            else:
                emit_normal_reply(msg)
            emit({"type": "turn_end", "message": {"role": "assistant", "content": []},
                  "toolResults": []})
            emit({"type": "agent_end", "messages": [], "willRetry": False})
            emit({"type": "agent_settled", "aborted": False})
        elif typ == "abort":
            respond(rid, typ, True)
            if hold_mode:
                emit({"type": "agent_end", "messages": [], "willRetry": False})
                emit({"type": "agent_settled", "aborted": True})
                hold_mode = False
        elif typ == "clear_queue":
            data = {"steering": list(steering), "followUp": list(follow_up)}
            steering.clear()
            follow_up.clear()
            respond(rid, typ, True, data)
            emit({"type": "queue_update", "steering": steering, "followUp": follow_up})
        elif typ == "compact":
            respond(rid, typ, True, {
                "summary": "fake summary",
                "firstKeptEntryId": "entry-1",
                "tokensBefore": 150000,
                "estimatedTokensAfter": 32000,
            })
        elif typ == "bash":
            cmd = req.get("command", "")
            if cmd.startswith("trunc"):
                full_path = "/tmp/fake-bash-full-%d.txt" % os.getpid()
                try:
                    with open(full_path, "w", encoding="utf-8") as fh:
                        fh.write("full output of " + cmd + "\n")
                except OSError:
                    full_path = ""
                respond(rid, typ, True, {"cancelled": False, "exitCode": 0,
                                         "truncated": True,
                                         "fullOutputPath": full_path,
                                         "output": "truncated output\n"})
            else:
                out = "ran: " + cmd + "\n"
                respond(rid, typ, True, {"cancelled": False, "exitCode": 0,
                                         "truncated": False, "output": out})
        elif typ == "abort_bash":
            respond(rid, typ, True)
        elif typ == "set_session_name":
            respond(rid, typ, True)
        else:
            respond(rid, typ, True, {})


if __name__ == "__main__":
    main()
