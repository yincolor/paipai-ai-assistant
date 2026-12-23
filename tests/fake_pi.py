#!/usr/bin/env python3
import argparse
import json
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
    args, _unknown = parser.parse_known_args()
    session_file = args.session
    streaming = False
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
        if typ == "get_state":
            respond(rid, typ, True, {
                "model": {"id": "fake-model", "provider": "fake"},
                "thinkingLevel": "high",
                "isStreaming": False,
                "isCompacting": False,
                "sessionFile": session_file,
                "sessionId": "fake-session",
                "sessionName": None,
                "messageCount": 0,
            })
        elif typ == "prompt":
            msg = req.get("message", "")
            respond(rid, typ, True)
            emit({"type": "agent_start"})
            emit({"type": "message_start", "message": {"role": "user", "content": msg}})
            emit({"type": "message_end", "message": {"role": "user", "content": msg}})
            if msg.startswith("tool:"):
                emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
                emit({"type": "tool_execution_start", "toolName": "bash", "args": {"command": msg[5:]}})
                emit({"type": "tool_execution_end", "toolName": "bash", "isError": False,
                      "durationMs": 12, "result": {"content": [{"type": "text", "text": "tool output"}]}})
            else:
                reply = "Echo: " + msg
                emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
                emit({"type": "message_update", "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
                half = len(reply) // 2
                for chunk in (reply[:max(1, half)], reply[max(1, half):]):
                    emit({"type": "message_update", "assistantMessageEvent": {"type": "text_delta", "delta": chunk}})
                    time.sleep(max(0, args.delay_ms) / 1000.0)
                emit({"type": "message_update", "assistantMessageEvent": {"type": "text_end", "content": reply}})
                emit({"type": "message_end", "message": {"role": "assistant",
                                                         "content": [{"type": "text", "text": reply}],
                                                         "stopReason": "stop"}})
            emit({"type": "turn_end", "message": {"role": "assistant", "content": []}, "toolResults": []})
            emit({"type": "agent_end", "messages": [], "willRetry": False})
            emit({"type": "agent_settled", "aborted": False})
        elif typ == "abort":
            respond(rid, typ, True)
        elif typ == "bash":
            cmd = req.get("command", "")
            out = "ran: " + cmd + "\n"
            respond(rid, typ, True, {"cancelled": False, "exitCode": 0, "truncated": False, "output": out})
        elif typ == "abort_bash":
            respond(rid, typ, True)
        elif typ == "set_session_name":
            respond(rid, typ, True)
        else:
            respond(rid, typ, True, {})


if __name__ == "__main__":
    main()
