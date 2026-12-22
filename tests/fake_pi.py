#!/usr/bin/env python3
"""Scriptable fake PI RPC subprocess for tests.

Speaks newline-delimited JSON on stdin/stdout. Only LF frames are written.
Special prompt messages:
  - "abortable": starts a run that only settles after an "abort" command.
  - "crash":     starts a run then exits with code 3.
  - "extdialog": emits an extension_ui_request select dialog and waits.
  - "tool":      emits a full tool-call/tool-execution event sequence.
  - anything else: emits a short normal assistant reply.
Options:
  --delay-ms N      delay every command response by N milliseconds
  --stderr-bytes N  write N bytes of stderr noise at startup
  --log PATH        append received commands (one JSON per line)
  --fail-start      print to stderr and exit 2 immediately
"""

import argparse
import json
import os
import sys
import time

parser = argparse.ArgumentParser()
parser.add_argument("--delay-ms", type=int, default=0)
parser.add_argument("--stderr-bytes", type=int, default=0)
parser.add_argument("--log", default=None)
parser.add_argument("--fail-start", action="store_true")
args = parser.parse_args()

out = sys.stdout.buffer
logf = open(args.log, "a", encoding="utf-8") if args.log else None
running = False
waiting_ext = None
blocked_ext_result = None
running_bash_id = None


def emit(record):
    data = json.dumps(record, ensure_ascii=False, separators=(",", ":"))
    out.write(data.encode("utf-8") + b"\n")
    out.flush()


def respond(req_id, command, success=True, data=None, error=None):
    rec = {"type": "response", "command": command, "success": success}
    if req_id is not None:
        rec["id"] = req_id
    if data is not None:
        rec["data"] = data
    if error is not None:
        rec["error"] = error
    emit(rec)


def model_obj(provider, model_id):
    return {
        "id": model_id,
        "name": model_id,
        "provider": provider,
        "reasoning": True,
        "input": ["text"],
        "contextWindow": 200000,
        "maxTokens": 8192,
    }


MODELS = [
    model_obj("fake", "fake-model-a"),
    model_obj("fake2", "fake-model-b"),
]


def session_file():
    return os.environ.get("FAKE_PI_SESSION_FILE", "/tmp/fake-pi-session.jsonl")


def emit_normal_prompt(message):
    reply = "Hello from fake pi"
    if message.startswith("echo:"):
        reply = message[5:]
    elif message == "big":
        reply = "x" * 200000
    emit({"type": "agent_start"})
    emit({"type": "turn_start"})
    emit({"type": "message_start",
          "message": {"role": "user", "content": message, "timestamp": 1}})
    emit({"type": "message_end",
          "message": {"role": "user", "content": message, "timestamp": 1}})
    emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_start", "contentIndex": 0}})
    half = len(reply) // 2
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_delta", "contentIndex": 0, "delta": reply[:half]}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_delta", "contentIndex": 0, "delta": reply[half:]}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_end", "contentIndex": 0, "content": reply}})
    emit({"type": "message_end",
          "message": {"role": "assistant",
                      "content": [{"type": "text", "text": reply}],
                      "stopReason": "stop"}})
    emit({"type": "turn_end",
          "message": {"role": "assistant", "content": []},
          "toolResults": []})
    emit({"type": "agent_end", "messages": [], "willRetry": False})
    emit({"type": "agent_settled", "aborted": False})


def emit_tool_prompt():
    emit({"type": "agent_start"})
    emit({"type": "turn_start"})
    emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "toolcall_start", "contentIndex": 0, "id": "call_1",
           "toolName": "bash"}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "toolcall_delta", "contentIndex": 0,
           "delta": "{\"command\":\"ls\"}"}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "toolcall_end", "contentIndex": 0,
           "toolCall": {"id": "call_1", "name": "bash",
                        "arguments": {"command": "ls"}}}})
    emit({"type": "message_end",
          "message": {"role": "assistant",
                      "content": [{"type": "toolCall", "id": "call_1",
                                   "name": "bash",
                                   "arguments": {"command": "ls"}}],
                      "stopReason": "toolUse"}})
    emit({"type": "tool_execution_start", "toolCallId": "call_1",
          "toolName": "bash", "args": {"command": "ls"}})
    emit({"type": "tool_execution_update", "toolCallId": "call_1",
          "toolName": "bash", "args": {"command": "ls"},
          "partialResult": {"content": [{"type": "text", "text": "a\n"}]}})
    emit({"type": "tool_execution_end", "toolCallId": "call_1",
          "toolName": "bash",
          "result": {"content": [{"type": "text", "text": "a\nb\n"}]},
          "isError": False, "durationMs": 12})
    emit({"type": "message_start", "message": {"role": "assistant", "content": []}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_start", "contentIndex": 0}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_delta", "contentIndex": 0, "delta": "done"}})
    emit({"type": "message_update", "assistantMessageEvent":
          {"type": "text_end", "contentIndex": 0, "content": "done"}})
    emit({"type": "message_end",
          "message": {"role": "assistant",
                      "content": [{"type": "text", "text": "done"}],
                      "stopReason": "stop"}})
    emit({"type": "turn_end", "message": {"role": "assistant", "content": []},
          "toolResults": []})
    emit({"type": "agent_end", "messages": [], "willRetry": False})
    emit({"type": "agent_settled", "aborted": False})


if args.stderr_bytes:
    chunk = b"stderr-noise-" * 1024
    remaining = args.stderr_bytes
    while remaining > 0:
        piece = chunk[:remaining]
        sys.stderr.buffer.write(piece)
        remaining -= len(piece)
    sys.stderr.buffer.flush()

if args.fail_start:
    sys.stderr.write("fake pi failed to start\n")
    sys.stderr.flush()
    sys.exit(2)

stdin = sys.stdin.buffer
while True:
    line = stdin.readline()
    if not line:
        break
    line = line.rstrip(b"\r\n")
    if not line:
        continue
    try:
        text = line.decode("utf-8")
    except UnicodeDecodeError:
        respond(None, "parse", False, error="invalid UTF-8 input")
        continue
    if logf:
        logf.write(text + "\n")
        logf.flush()
    try:
        obj = json.loads(text)
        if not isinstance(obj, dict):
            raise ValueError("not an object")
    except Exception as exc:  # noqa: BLE001
        respond(None, "parse", False, error=f"Failed to parse command: {exc}")
        continue

    if args.delay_ms > 0:
        time.sleep(args.delay_ms / 1000.0)

    cmd = obj.get("type")
    req_id = obj.get("id")

    if cmd == "extension_ui_response":
        ext_id = obj.get("id")
        if waiting_ext and ext_id == waiting_ext:
            waiting_ext = None
            value = obj.get("value")
            if obj.get("cancelled"):
                value = None
            emit({"type": "session_info_changed",
                  "name": f"chosen:{value}" if value is not None else "cancelled"})
            emit({"type": "agent_start"})
            emit({"type": "agent_settled", "aborted": False})
        continue

    if cmd == "get_state":
        streaming = running or waiting_ext is not None
        data = {
            "model": MODELS[0],
            "thinkingLevel": "medium",
            "isStreaming": streaming,
            "isCompacting": False,
            "sessionFile": session_file(),
            "sessionId": "fake-session",
            "sessionName": "fake",
            "autoCompactionEnabled": True,
            "autoRetryEnabled": True,
            "messageCount": 2,
            "pendingMessageCount": 0,
        }
        respond(req_id, "get_state", True, data=data)
    elif cmd == "get_available_models":
        respond(req_id, "get_available_models", True, data={"models": MODELS})
    elif cmd == "get_available_thinking_levels":
        respond(req_id, "get_available_thinking_levels", True,
                data={"levels": ["off", "low", "medium", "high"]})
    elif cmd == "set_model":
        provider = obj.get("provider")
        model_id = obj.get("modelId")
        found = next((m for m in MODELS
                      if m["provider"] == provider and m["id"] == model_id), None)
        if found:
            respond(req_id, "set_model", True, data=found)
        else:
            respond(req_id, "set_model", False,
                    error=f"Model not found: {provider}/{model_id}")
    elif cmd == "prompt":
        if running or waiting_ext is not None:
            if obj.get("streamingBehavior") is None:
                respond(req_id, "prompt", False,
                        error="Agent is already streaming")
                continue
        message = obj.get("message") or ""
        respond(req_id, "prompt", True, data={"disposition": "started"})
        if message == "abortable":
            running = True
            emit({"type": "agent_start"})
            emit({"type": "message_start",
                  "message": {"role": "assistant", "content": []}})
            emit({"type": "message_update", "assistantMessageEvent":
                  {"type": "text_start", "contentIndex": 0}})
            emit({"type": "message_update", "assistantMessageEvent":
                  {"type": "text_delta", "contentIndex": 0,
                   "delta": "working..."}})
        elif message == "crash":
            emit({"type": "agent_start"})
            sys.stderr.write("fake pi crashing\n")
            sys.stderr.flush()
            os._exit(3)
        elif message == "extdialog":
            waiting_ext = "ui-1"
            emit({"type": "extension_ui_request", "id": "ui-1",
                  "method": "select", "title": "Pick one",
                  "options": ["Allow", "Block"]})
        elif message == "tool":
            emit_tool_prompt()
        else:
            emit_normal_prompt(message)
    elif cmd == "abort":
        respond(req_id, "abort", True)
        if running:
            running = False
            emit({"type": "agent_settled", "aborted": True})
    elif cmd == "abort_bash":
        if running_bash_id is not None:
            bid = running_bash_id
            running_bash_id = None
            respond(bid, "bash", True, data={
                "output": "working\n", "exitCode": -1, "cancelled": True,
                "truncated": False})
        respond(req_id, "abort_bash", True, data={})
    elif cmd == "bash":
        command = obj.get("command") or ""
        if running_bash_id is not None:
            respond(req_id, "bash", False, error="bash already running")
            continue
        if command == "hold":
            running_bash_id = req_id
            emit({"type": "bash_execution_update", "id": req_id,
                  "delta": "working\n"})
            continue
        if command.startswith("stream"):
            chunks = ["line1\n", "line2\n"]
            for ch in chunks:
                emit({"type": "bash_execution_update", "id": req_id,
                      "delta": ch})
            respond(req_id, "bash", True, data={
                "output": "".join(chunks), "exitCode": 0,
                "cancelled": False, "truncated": False})
        elif command == "fail":
            emit({"type": "bash_execution_update", "id": req_id,
                  "delta": "boom\n"})
            respond(req_id, "bash", True, data={
                "output": "boom\n", "exitCode": 2,
                "cancelled": False, "truncated": False})
        elif command == "truncated":
            respond(req_id, "bash", True, data={
                "output": "partial\n", "exitCode": 0,
                "cancelled": False, "truncated": True,
                "fullOutputPath": "/tmp/full.log"})
        else:
            respond(req_id, "bash", True, data={
                "output": command + "\n", "exitCode": 0,
                "cancelled": False, "truncated": False})
    elif cmd in ("abort_retry", "clear_queue", "compact",
                 "new_session", "set_auto_compaction", "set_auto_retry",
                 "set_thinking_level", "set_steering_mode",
                 "set_follow_up_mode", "set_session_name", "switch_session",
                 "cycle_model", "cycle_thinking_level"):
        respond(req_id, cmd, True, data={})
    elif cmd == "get_commands":
        respond(req_id, "get_commands", True, data={"commands": []})
    elif cmd == "get_messages":
        respond(req_id, "get_messages", True, data={"messages": [
            {"role": "user", "content": "previous question", "timestamp": 1},
            {"role": "assistant",
             "content": [{"type": "text", "text": "previous answer"}],
             "stopReason": "stop", "timestamp": 2},
        ]})
    elif cmd == "get_session_stats":
        respond(req_id, "get_session_stats", True, data={
            "sessionFile": session_file(), "sessionId": "fake-session",
            "userMessages": 1, "assistantMessages": 1,
            "toolCalls": 0, "toolResults": 0, "totalMessages": 2,
            "tokens": {"input": 10, "output": 5, "cacheRead": 0,
                       "cacheWrite": 0, "total": 15},
            "cost": 0.001,
            "contextUsage": {"tokens": 100, "contextWindow": 200000,
                             "percent": 0.05},
        })
    else:
        respond(req_id, cmd or "", False, error=f"Unknown command: {cmd}")

if logf:
    logf.close()
