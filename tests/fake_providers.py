#!/usr/bin/env python3
"""Stand-ins for the four kinds of provider Inkling talks to, for tests.

  /openai/v1     chat completions (what most providers speak)
  /responses/v1  OpenAI responses
  /anthropic/v1  Anthropic messages
  /gemini/v1beta Google Gemini

Each answers in the provider's own streaming format. Requests are appended to
the log file given as the second argument, one JSON object per line.
"""
import json, sys, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
LOG = sys.argv[2] if len(sys.argv) > 2 else None
KEY = "test-key"
ANSWER = ["The sky is **blue** because air scatters ", "short wavelengths most.\n\n", "- Blue: 450 nm\n- Red: 700 nm\n\n",
          "```python\nprint((700 / 450) ** 4)\n```\n"]
THOUGHT = ["The user asks about the sky. ", "Rayleigh scattering explains it."]


def is_title(body):
    return "short title" in json.dumps(body)


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def send_json(self, status, obj):
        data = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def start_sse(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

    def ev(self, obj, event=None):
        s = (f"event: {event}\n" if event else "") + "data: " + (obj if isinstance(obj, str) else json.dumps(obj)) + "\n\n"
        self.wfile.write(s.encode())
        self.wfile.flush()
        time.sleep(0.03)

    def authed(self):
        h = self.headers
        return KEY in (h.get("Authorization", ""), ) or h.get("Authorization") == f"Bearer {KEY}" or h.get("x-api-key") == KEY or h.get("x-goog-api-key") == KEY

    def do_GET(self):
        if not self.authed():
            return self.send_json(401, {"error": {"message": "Incorrect API key provided."}})
        p = self.path.split("?")[0]
        if p == "/openai/v1/models" or p == "/responses/v1/models":
            return self.send_json(200, {"data": [{"id": "fast-model", "created": 2}, {"id": "strict-model", "created": 3},
                                                 {"id": "think-tags", "created": 1}, {"id": "text-embedding-3", "created": 9}]})
        if p == "/anthropic/v1/models":
            return self.send_json(200, {"data": [{"id": "claude-opus-5-5", "display_name": "Claude Opus 5.5", "created_at": "2026-09-01T00:00:00Z"},
                                                 {"id": "old-model", "display_name": "Old Model", "created_at": "2025-01-01T00:00:00Z"}]})
        if p == "/gemini/v1beta/models":
            return self.send_json(200, {"models": [{"name": "models/gemini-test", "displayName": "Gemini Test", "supportedGenerationMethods": ["generateContent"]},
                                                   {"name": "models/embedding-1", "supportedGenerationMethods": ["embedContent"]}]})
        self.send_json(404, {"error": {"message": "not found"}})

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(n)
        try:
            body = json.loads(raw)
        except Exception:
            return self.send_json(400, {"error": {"message": "bad json"}})
        if LOG:
            with open(LOG, "a") as f:
                f.write(json.dumps({"path": self.path, "headers": {k.lower(): v for k, v in self.headers.items()}, "body": body}) + "\n")
        if not self.authed():
            return self.send_json(401, {"error": {"message": "Incorrect API key provided."}})
        p = self.path.split("?")[0]
        if p == "/openai/v1/chat/completions":
            return self.openai(body)
        if p == "/responses/v1/responses":
            return self.oai_responses(body)
        if p == "/anthropic/v1/messages":
            return self.anthropic(body)
        if p.startswith("/gemini/v1beta/models/") and p.endswith(":streamGenerateContent"):
            return self.gemini(body)
        self.send_json(404, {"error": {"message": "not found"}})

    def openai(self, body):
        model = body.get("model")
        if model == "strict-model" and ("reasoning_effort" in body or "stream_options" in body):
            return self.send_json(400, {"error": {"message": "Unrecognized request argument supplied: reasoning_effort", "type": "invalid_request_error"}})
        if model == "missing":
            return self.send_json(404, {"error": {"message": "The model `missing` does not exist"}})
        if model == "whole":       # a server that ignores "stream"
            return self.send_json(200, {"choices": [{"message": {"role": "assistant", "content": "A whole answer."}, "finish_reason": "stop"}],
                                        "usage": {"prompt_tokens": 5, "completion_tokens": 4}})
        self.start_sse()
        ch = lambda d, fr=None: {"id": "c1", "object": "chat.completion.chunk", "choices": [{"index": 0, "delta": d, "finish_reason": fr}]}
        if is_title(body):
            self.ev(ch({"content": '"Why the Sky Is Blue."'}))
        elif model == "think-tags":
            for piece in ["<thi", "nk>Let me think", " about it.</th", "ink>\n\nThe answer", " is 42."]:
                self.ev(ch({"content": piece}))
        else:
            self.ev(ch({"role": "assistant", "content": ""}))
            if "reasoning_effort" in body or "reasoning" in body:
                for t in THOUGHT:
                    self.ev(ch({"reasoning_content": t}))
            for t in ANSWER:
                self.ev(ch({"content": t}))
            if body.get("plugins"):
                self.ev(ch({"annotations": [{"type": "url_citation", "url_citation": {"url": "https://example.org/sky", "title": "Sky"}}]}))
        self.ev(ch({}, "stop"))
        if body.get("stream_options", {}).get("include_usage"):
            self.ev({"id": "c1", "choices": [], "usage": {"prompt_tokens": 21, "completion_tokens": 34}})
        self.ev("[DONE]")

    def oai_responses(self, body):
        self.start_sse()
        if is_title(body):
            self.ev({"type": "response.output_text.delta", "delta": "Sky Colour"})
        else:
            if "reasoning" in body:
                self.ev({"type": "response.output_item.added", "item": {"type": "reasoning"}})
                self.ev({"type": "response.reasoning_summary_part.added"})
                for t in THOUGHT:
                    self.ev({"type": "response.reasoning_summary_text.delta", "delta": t})
            if body.get("tools"):
                self.ev({"type": "response.web_search_call.searching"})
                self.ev({"type": "response.web_search_call.completed"})
            for t in ANSWER:
                self.ev({"type": "response.output_text.delta", "delta": t})
            if body.get("tools"):
                self.ev({"type": "response.output_text.annotation.added", "annotation": {"type": "url_citation", "url": "https://example.org/r", "title": "R"}})
        self.ev({"type": "response.completed", "response": {"status": "completed", "usage": {"input_tokens": 11, "output_tokens": 22}}})

    def anthropic(self, body):
        model = body.get("model")
        ver = self.headers.get("anthropic-version")
        if model == "old-model" and ("thinking" in body or "output_config" in body):
            return self.send_json(400, {"type": "error", "error": {"type": "invalid_request_error", "message": "thinking.type: adaptive is not supported for this model"}})
        if ver not in ("2026-10-21", "2023-06-01"):
            return self.send_json(400, {"type": "error", "error": {"type": "invalid_request_error", "message": "bad version"}})
        if "temperature" in body:
            return self.send_json(400, {"type": "error", "error": {"type": "invalid_request_error", "message": "temperature is not accepted"}})
        self.start_sse()
        self.ev({"type": "message_start", "message": {"id": "m1", "model": model, "usage": {"input_tokens": 30, "output_tokens": 1}}}, "message_start")
        i = 0
        if is_title(body):
            self.ev({"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}}, "content_block_start")
            self.ev({"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "Why the sky is blue"}}, "content_block_delta")
            self.ev({"type": "content_block_stop", "index": 0}, "content_block_stop")
        else:
            if body.get("thinking", {}).get("display") == "summarized":
                self.ev({"type": "content_block_start", "index": i, "content_block": {"type": "thinking", "thinking": ""}}, "content_block_start")
                for t in THOUGHT:
                    self.ev({"type": "content_block_delta", "index": i, "delta": {"type": "thinking_delta", "thinking": t}}, "content_block_delta")
                self.ev({"type": "content_block_delta", "index": i, "delta": {"type": "signature_delta", "signature": "abc"}}, "content_block_delta")
                self.ev({"type": "content_block_stop", "index": i}, "content_block_stop")
                i += 1
            self.ev({"type": "ping"}, "ping")
            if body.get("tools"):
                self.ev({"type": "content_block_start", "index": i, "content_block": {"type": "server_tool_use", "id": "s1", "name": "web_search", "input": {}}}, "content_block_start")
                self.ev({"type": "content_block_delta", "index": i, "delta": {"type": "input_json_delta", "partial_json": "{\"query\": \"sky\"}"}}, "content_block_delta")
                self.ev({"type": "content_block_stop", "index": i}, "content_block_stop")
                i += 1
                self.ev({"type": "content_block_start", "index": i, "content_block": {"type": "web_search_tool_result", "tool_use_id": "s1", "content": [
                    {"type": "web_search_result", "url": "https://example.org/a", "title": "A"}, {"type": "web_search_result", "url": "https://example.org/b", "title": "B"}]}}, "content_block_start")
                self.ev({"type": "content_block_stop", "index": i}, "content_block_stop")
                i += 1
            for k, t in enumerate(ANSWER):
                self.ev({"type": "content_block_start", "index": i, "content_block": {"type": "text", "text": ""}}, "content_block_start")
                if body.get("tools") and k == 0:
                    self.ev({"type": "content_block_delta", "index": i, "delta": {"type": "citations_delta", "citation": {
                        "type": "web_search_result_location", "url": "https://example.org/b", "title": "B", "cited_text": "x"}}}, "content_block_delta")
                self.ev({"type": "content_block_delta", "index": i, "delta": {"type": "text_delta", "text": t}}, "content_block_delta")
                self.ev({"type": "content_block_stop", "index": i}, "content_block_stop")
                i += 1
        self.ev({"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 77}}, "message_delta")
        self.ev({"type": "message_stop"}, "message_stop")

    def gemini(self, body):
        tc = body.get("generationConfig", {}).get("thinkingConfig", {})
        if "thinkingLevel" in tc:
            return self.send_json(400, {"error": {"code": 400, "message": "Unknown name thinkingLevel", "status": "INVALID_ARGUMENT"}})
        self.start_sse()
        part = lambda p, **kw: {"candidates": [{"content": {"role": "model", "parts": [p]}, **kw}]}
        if is_title(body):
            self.ev(part({"text": "Blue sky, briefly"}))
        else:
            if tc.get("includeThoughts"):
                for t in THOUGHT:
                    self.ev(part({"text": t, "thought": True}))
            for t in ANSWER[:-1]:
                self.ev(part({"text": t}))
            extra = {"groundingMetadata": {"groundingChunks": [{"web": {"uri": "https://example.org/g", "title": "example.org"}}]}} if body.get("tools") else {}
            last = part({"text": ANSWER[-1]}, finishReason="STOP", **extra)
            last["usageMetadata"] = {"promptTokenCount": 9, "candidatesTokenCount": 40, "thoughtsTokenCount": 12}
            self.ev(last)


import os
ThreadingHTTPServer((os.environ.get("BIND", "127.0.0.1"), PORT), H).serve_forever()
