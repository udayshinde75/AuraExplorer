#!/usr/bin/env python3
"""TEST DOUBLE. Speaks the HTTP formats of Ollama and OpenAI with rule-based replies.

Used only by the automated tests, so that they need no model, key or network. The application never starts
or ships it. Standard library only. Prints FAKE_LLM_READY <port>.

Behaviour is chosen by the model name:
  *slow*   pauses between tokens          *hang*  accepts the request and never answers
  *drop*   breaks off mid-answer          *fail*  answers HTTP 500
  *empty*  returns no text                anything not listed by /api/tags: 404
"""

from __future__ import annotations

import json
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from socketserver import TCPServer

MODELS = ["test-model", "test-slow", "test-hang", "test-drop", "test-fail", "test-empty"]
API_KEY = "sk-test-abcdefghijklmnop"


class Recorder:
    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.requests: list[dict] = []
        self.aborted = 0


def sources_in(prompt: str) -> list[tuple[int, str]]:
    found = re.findall(r"<<SOURCE (\d+) (\w+)[^\n]*>>\n(.*?)\n<<END SOURCE \1 \2>>", prompt, re.DOTALL)
    return [(int(n), text) for n, _, text in found]


def first_sentence(text: str) -> str:
    text = " ".join(line for line in text.split("\n") if not line.startswith("```"))
    return re.split(r"(?<=[.!?])\s", text.strip())[0][:200]


def reply_for(messages: list[dict], schema: dict | None) -> str:
    system = next((m["content"] for m in messages if m["role"] == "system"), "")
    user = messages[-1]["content"]
    if schema and "steps" in schema.get("properties", {}):
        return plan_reply(user)
    if schema and "tool" in schema.get("properties", {}):
        return json.dumps(decide(user))
    sources = sources_in(user) or sources_in(system)
    if "Write the notes" in user:
        if "irrelevant" in sources[0][1].lower():
            return "NOT RELEVANT"
        lines = [s for s in re.split(r"(?<=[.!?])\s+|\n", sources[0][1]) if len(s) > 20][:3]
        return "\n".join(f"- {line}" for line in lines)
    if schema and "aspects" in schema.get("properties", {}):
        return json.dumps({"aspects": ["Ownership", "Cost"]})
    if schema and "aspect_1" in schema.get("properties", {}):
        return json.dumps(
            {"aspect_1": re.search(r"Notes on source \[\d+\][^\n]*\n- ([^\n]*)", user)[1], "aspect_2": ""}
        )
    if schema and "common" in schema.get("properties", {}):
        ids = schema["properties"]["common"]["items"]["properties"]["sources"]["items"]["enum"]
        return json.dumps(
            {
                "common": [{"text": "All describe memory management.", "sources": ids}],
                "differences": [{"text": "They differ.", "sources": ids}],
                "final": "[1] teleports quantum bananas." if "FALSE CONCLUSION" in user else "Choose by ownership.",
            }
        )
    if sources:
        match = re.search(r'previous answer: "(.*?)"\)', user, re.DOTALL)
        lead = f"About '{match.group(1)}': " if match else ""
        body = " ".join(f"{first_sentence(text)} [{n}]" for n, text in sources[:3])
        return f"{lead}{body} An invented claim [99]. Interpretation: this matters."
    return f"General answer to: {user[:80]}"


def plan_reply(user: str) -> str:
    urls = re.findall(r"https?://\S+", user.split("FORCE")[0])
    steps = [{"description": f"Open {u}", "url": u.rstrip(".,")} for u in urls]
    steps.append({"description": "Compare the findings and report", "url": ""})
    return json.dumps({"goal": "Complete the task", "steps": steps, "topic": ""})


def decide(user: str) -> dict:
    blank = {"thought": "test", "tool": "finish", "url": "", "ref": "", "value": "", "direction": "", "tab_id": 0}
    done = user.split("DONE SO FAR:")[1].split("NOTES TAKEN FROM")[0]
    if (forced := re.search(r"FORCE (\{.*?\})", user)) and "REJECTED" not in user:
        action = json.loads(forced.group(1))
        if f" {action['tool']} " not in done:
            return {**blank, **action}
    notes = int(re.search(r"NOTES TAKEN FROM (\d+)", user).group(1))
    links = re.findall(r"^(?:(e\d+) )?link '(.*?)' -> (\S+)", user, re.MULTILINE)
    if notes < 3 and links and "REJECTED" not in user:
        return {**blank, "tool": "create_tab", "url": links[0][2]}
    if notes == 0 and "REJECTED" not in user:
        base = re.search(r"SEARCH THE WEB: navigate to (\S+)", user).group(1)
        return {**blank, "tool": "navigate", "url": base + "memory+management"}
    return blank


class QuietServer(ThreadingHTTPServer):
    daemon_threads = True

    def server_bind(self) -> None:
        # HTTPServer also looks up the name of the address, which takes many seconds on some Macs.
        TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]

    def handle_error(self, request, client_address) -> None:
        if not isinstance(sys.exc_info()[1], ConnectionError):
            super().handle_error(request, client_address)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    recorder: Recorder

    def log_message(self, *args) -> None:
        pass

    def send_json(self, value, status: int = 200) -> None:
        body = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def chunk(self, text: str) -> None:
        data = text.encode()
        self.wfile.write(f"{len(data):x}\r\n".encode() + data + b"\r\n")
        self.wfile.flush()

    def do_GET(self) -> None:
        if self.path == "/_requests":
            with self.recorder.lock:
                self.send_json({"requests": self.recorder.requests, "aborted": self.recorder.aborted})
        elif self.path == "/api/version":
            self.send_json({"version": "0.0.0-test"})
        elif self.path == "/api/tags":
            models = [{"name": m, "capabilities": ["completion"]} for m in MODELS]
            models.append({"name": "test-embed", "capabilities": ["embedding"]})
            models.append({"name": "big-model:cloud", "remote_host": "https://ollama.com:443"})
            self.send_json({"models": models})
        elif self.path == "/v1/models":
            if self.authorised():
                self.send_json({"data": [{"id": "gpt-test"}, {"id": "gpt-test-audio"}, {"id": "text-embedding-x"}]})
        else:
            self.send_json({"error": "not found"}, 404)

    def authorised(self) -> bool:
        if self.headers.get("Authorization") == f"Bearer {API_KEY}":
            return True
        text = f"Incorrect API key provided: {self.headers.get('Authorization', '')}"
        self.send_json({"error": {"code": "invalid_api_key", "message": text}}, 401)
        return False

    def do_POST(self) -> None:
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        with self.recorder.lock:
            self.recorder.requests.append({"path": self.path, "body": body})
        if self.path == "/api/embed":
            self.send_json({"embeddings": [embed(t) for t in body["input"]]})
        elif self.path == "/api/chat":
            self.generate(body, body.get("format"), self.ollama_event, lambda: None)
        elif self.path == "/v1/chat/completions":
            if not self.authorised():
                return
            if "reasoning" in body["model"] and "temperature" in body:
                message = "Unsupported value: 'temperature' does not support 0.2 with this model."
                self.send_json({"error": {"code": "unsupported_value", "message": message}}, 400)
                return
            if "limited" in body["model"]:
                self.send_json({"error": {"code": "rate_limit_exceeded", "message": "slow down"}}, 429)
                return
            schema = body.get("response_format", {}).get("json_schema", {}).get("schema")
            self.generate(body, schema, self.openai_event, lambda: self.chunk("data: [DONE]\n\n"))
        else:
            self.send_json({"error": "not found"}, 404)

    def ollama_event(self, text: str, done: bool) -> None:
        self.chunk(json.dumps({"message": {"role": "assistant", "content": text}, "done": done}) + "\n")

    def openai_event(self, text: str, done: bool) -> None:
        choice = {"delta": {"content": text} if text else {}, "finish_reason": "stop" if done else None}
        self.chunk(f"data: {json.dumps({'choices': [choice]})}\n\n")

    def generate(self, body: dict, schema: dict | None, event, end) -> None:
        model = body["model"]
        if model not in MODELS and not model.startswith("gpt-test"):
            error = f"model '{model}' not found"
            self.send_json({"error": error if self.path.startswith("/api") else {"message": error}}, 404)
            return
        if "fail" in model:
            error = "the model crashed"
            self.send_json({"error": error if self.path.startswith("/api") else {"message": error}}, 500)
            return
        if "hang" in model:
            time.sleep(30)
            return
        text = "" if "empty" in model else reply_for(body["messages"], schema)
        self.send_response(200)
        self.send_header("Content-Type", "application/x-ndjson")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        try:
            for n, piece in enumerate(re.findall(r"\S+\s*|\s+", text)):
                if "drop" in model and n == 2:
                    self.close_connection = True
                    self.connection.close()
                    return
                if "slow" in model:
                    time.sleep(0.15)
                event(piece, False)
            event("", True)
            end()
            self.chunk("")
        except (BrokenPipeError, ConnectionResetError, ValueError, OSError):
            with self.recorder.lock:
                self.recorder.aborted += 1
            self.close_connection = True


CONCEPTS = [("car", "vehicle", "automobile"), ("memory", "heap", "pointer"), ("cook", "recipe", "food")]


def embed(text: str) -> list[float]:
    """Synonyms share a dimension, which is enough to tell semantic from keyword retrieval."""
    low = text.lower()
    vector = [float(sum(low.count(word) for word in group)) for group in CONCEPTS]
    return [*vector, 0.05]


def start(port: int = 0) -> tuple[ThreadingHTTPServer, Recorder]:
    recorder = Recorder()
    handler = type("BoundHandler", (Handler,), {"recorder": recorder})
    server = QuietServer(("127.0.0.1", port), handler)
    threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True).start()
    return server, recorder


if __name__ == "__main__":
    server, _ = start(int(sys.argv[1]) if len(sys.argv) > 1 else 0)
    print(f"FAKE_LLM_READY {server.server_address[1]}", flush=True)
    try:
        sys.stdin.buffer.read()  # ends with the process that started it
    except KeyboardInterrupt:
        pass
