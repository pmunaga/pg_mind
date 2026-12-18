#!/usr/bin/env python3
"""A mock LLM server for tests and demos. Standard library only.

It speaks the wire formats of OpenAI, Claude, Gemini and Ollama. Replies are
deterministic. Text sent to the model can carry a directive:

    <<REPLY text>>       answer with exactly this text
    <<STATUS code>>      fail with this HTTP status; a message may follow the code
    <<FLAKY n code>>     fail n times with this status, then answer normally
    <<RAW text>>         send this as the whole response body
    <<PAGE code>>        fail with this HTTP status and an HTML page, as a proxy would
    <<HANG seconds>>     answer late
    <<TRUNCATE text>>    answer, but report that the token limit was hit
    <<REFUSE reason>>    decline
    <<EMPTY>>            a response without any message
    <<REDIRECT>>         HTTP 302
    <<DROP>>             close the connection without answering
    <<BADUTF8>>          a body that is not UTF-8
    <<CJK>>              a raw UTF-8 body with a CJK character
    <<ZERO>>             an all-zero embedding

Without a directive, simple rules produce a plausible answer, so the examples in
the manual can be tried without any LLM.

Usage: mock_llm.py [--port N] [--port-file F] [--capture F]
"""
import argparse
import hashlib
import json
import re
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

LOCK = threading.Lock()
FLAKY = {}
CAPTURE = None

PII = [
    ("EMAIL", r"[\w.+-]+@[\w-]+\.[\w.]*\w"),
    ("PHONE_NUMBER", r"\+?\d[\d -]{7,}\d"),
    ("IP_ADDRESS", r"\b\d{1,3}(?:\.\d{1,3}){3}\b"),
]


def directive(text, name):
    m = re.search(r"<<" + name + r"(?: (.*?))?>>", text, re.S)
    return (m.group(1) or "") if m else None


def user_input(text):
    """The part of the message that came from the user's data."""
    m = re.search(r"<input>\n(.*)\n</input>", text, re.S)
    return m.group(1) if m else text.rpartition("\nInput:\n")[2]


def smart_reply(text, schema):
    """A plausible answer, chosen by the schema that was asked for."""
    data = user_input(text)
    if schema is None:
        return "MOCK: " + " ".join(data.split())[:60]
    props = schema.get("properties", {})
    task, _, _ = text.partition("<input>")
    if "\nAspects:\n" in task or task.startswith("Aspects:\n"):
        aspects = dict(re.findall(r"^(\w+)(?:: (.*))?$", task.partition("Aspects:\n")[2], re.M))
        good = bool(re.search(r"\b(love|great|good|excellent)\b", data, re.I))
        bad = bool(re.search(r"\b(hate|bad|terrible|slow)\b", data, re.I))
        mood = {(1, 0): "positive", (0, 1): "negative", (1, 1): "mixed"}.get((good, bad), "neutral")
        return json.dumps({
            k: mood if k == "overall" or (aspects.get(k) or k).lower() in data.lower() else "unknown"
            for k in props})
    if "Answer each question" in text:
        words = data.split()
        answers = {}
        for k in re.findall(r"^(\w+): ", text.partition("Questions:\n")[2], re.M):
            if k in props:
                word = words[len(answers) % len(words)]
                nested = props[k]["type"] == "object"
                answers[k] = {"value": word, "confidence": 0.9, "quote": word} if nested else word
        return json.dumps(answers)
    if "result" in props:
        return json.dumps({"result": bool(re.search(r"\b(true|yes|paris)\b", data, re.I))})
    if "labels" in props:
        options = props["labels"]["items"]["enum"]
        hits = [o for o in options if o.lower() in data.lower()]
        multi = "every category" in text
        return json.dumps({"labels": hits if multi else (hits or options)[:1]})
    if "entities" in props:
        wanted = props["entities"]["items"]["properties"]["category"]["enum"]
        return json.dumps({"entities": [
            {"category": c, "text": t}
            for c, rx in PII if c in wanted for t in dict.fromkeys(re.findall(rx, data))]})
    if "pages" in props:
        return json.dumps({"page_count": 3, "pages": [
            {"index": i, "content": f"# Page {i}"} for i in range(3)]})
    if "segments" in props:
        return json.dumps({"duration": 2.5, "segments": [
            {"start": 0, "end": 1, "text": "Hello", "speaker": "A"},
            {"start": 1, "end": 2.5, "text": "Hi", "speaker": "B"}]})
    if "duration" in props:
        return json.dumps({"text": "Hello from Gemini", "duration": 2.5})
    return json.dumps({k: "mock" for k in props})


def embedding(text):
    """Hashed bag of words: equal texts give 1, related texts are close."""
    if directive(text, "ZERO") is not None:
        return [0.0] * 8
    vec = [0.0] * 32
    for word in re.findall(r"\w+", text.lower()):
        vec[hashlib.sha256(word.encode()).digest()[0] % 32] += 1.0
    return vec


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def send(self, status, body, headers=None):
        data = body if isinstance(body, bytes) else (
            body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def capture(self, body):
        if CAPTURE:
            with LOCK, open(CAPTURE, "a") as f:
                f.write(json.dumps({
                    "path": self.path,
                    "headers": {k.lower(): v for k, v in self.headers.items()},
                    "body": body}) + "\n")

    def special(self, text):
        """Handle directives that replace the normal response."""
        hang = directive(text, "HANG")
        if hang:
            time.sleep(float(hang))
        status = directive(text, "STATUS")
        if status:
            code, _, message = status.partition(" ")
            self.send(int(code), {"error": {"message": message or f"mock error {code}"}})
            return True
        flaky = directive(text, "FLAKY")
        if flaky:
            n, code = flaky.split()
            with LOCK:
                seen = FLAKY.get(text, 0)
                FLAKY[text] = seen + 1
            if seen < int(n):
                self.send(int(code), {"error": "try again"})
                return True
        page = directive(text, "PAGE")
        if page:
            self.send(int(page), "<html><body><h1>Not Found</h1></body></html>")
            return True
        raw = directive(text, "RAW")
        if raw is not None:
            self.send(200, raw)
            return True
        if directive(text, "REDIRECT") is not None:
            self.send(302, "", {"Location": "/elsewhere"})
            return True
        if directive(text, "BADUTF8") is not None:
            self.send(200, b'{"x": "\xff\xfe"}')
            return True
        if directive(text, "CJK") is not None:
            self.send(200, "{\"choices\": [{\"message\": {\"content\": \"\u65e5\"}}]}")
            return True
        if directive(text, "DROP") is not None:
            self.close_connection = True
            self.connection.close()
            return True
        return False

    def do_POST(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if "multipart/form-data" in self.headers.get("Content-Type", ""):
            return self.transcription(raw)
        try:
            body = json.loads(raw)
        except ValueError:
            return self.send(400, {"error": {"message": "request is not JSON"}})
        self.capture(body)

        auth = " ".join(self.headers.get(h, "") for h in
                        ("Authorization", "x-api-key", "x-goog-api-key"))
        if "bad-key" in auth:
            return self.send(401, {"error": {"message": "invalid API key"}})

        path = self.path
        if path.endswith("/chat/completions"):
            self.openai_chat(body)
        elif path.endswith("/v1/messages"):
            self.claude_chat(body)
        elif path.endswith(":generateContent"):
            self.gemini_chat(body)
        elif path.endswith("/api/chat"):
            self.ollama_chat(body)
        elif path.endswith("/embeddings"):
            item = body["input"][0]
            text = item if isinstance(item, str) else json.dumps(item)
            if not self.special(text):
                self.send(200, {"data": [{"index": 0, "embedding": embedding(text)}]})
        elif path.endswith("/api/embed"):
            if not self.special(body["input"][0]):
                self.send(200, {"embeddings": [embedding(body["input"][0])]})
        elif path.endswith(":embedContent"):
            text = json.dumps(body["content"]["parts"][0])
            if not self.special(text):
                self.send(200, {"embedding": {"values": embedding(text)}})
        else:
            self.send(404, {"error": {"message": "no such endpoint"}})

    def answer(self, text, schema):
        """Returns (reply, finish) where finish is stop, length or refusal."""
        if directive(text, "REFUSE") is not None:
            return directive(text, "REFUSE"), "refusal"
        if directive(text, "TRUNCATE") is not None:
            return directive(text, "TRUNCATE"), "length"
        reply = directive(text, "REPLY")
        return (smart_reply(text, schema) if reply is None else reply), "stop"

    def openai_chat(self, body):
        content = body["messages"][-1]["content"]
        text = content if isinstance(content, str) else "\n".join(
            p.get("text", "") for p in content)
        if self.special(text):
            return
        schema = body.get("response_format", {}).get("json_schema", {}).get("schema")
        reply, finish = self.answer(text, schema)
        message = {"role": "assistant", "content": reply}
        if finish == "refusal":
            message, finish = {"role": "assistant", "content": None, "refusal": reply}, "stop"
        choices = [{"index": 0, "message": message, "finish_reason": finish}]
        if directive(text, "EMPTY") is not None:
            choices = []
        self.send(200, {"model": body["model"] + "-served", "choices": choices,
                        "usage": {"prompt_tokens": 11, "completion_tokens": 7}})

    def claude_chat(self, body):
        text = "\n".join(p.get("text", "") for p in body["messages"][-1]["content"])
        if self.special(text):
            return
        schema = body.get("output_config", {}).get("format", {}).get("schema")
        reply, finish = self.answer(text, schema)
        res = {"model": body["model"], "usage": {"input_tokens": 11, "output_tokens": 7},
               "stop_reason": {"stop": "end_turn", "length": "max_tokens"}.get(finish, finish),
               "content": [{"type": "thinking", "thinking": "hidden"},
                           {"type": "text", "text": reply}]}
        if finish == "refusal":
            res["content"] = []
            res["stop_details"] = {"type": "refusal", "explanation": reply}
        if directive(text, "EMPTY") is not None:
            res["content"] = []
        self.send(200, res)

    def gemini_chat(self, body):
        text = "\n".join(p.get("text", "") for p in body["contents"][-1]["parts"])
        if self.special(text):
            return
        schema = body.get("generationConfig", {}).get("responseJsonSchema")
        reply, finish = self.answer(text, schema)
        if finish == "refusal":
            return self.send(200, {"promptFeedback": {"blockReason": "SAFETY"}})
        if directive(text, "EMPTY") is not None:
            return self.send(200, {"candidates": []})
        self.send(200, {
            "modelVersion": "gemini-mock",
            "candidates": [{"finishReason": {"stop": "STOP", "length": "MAX_TOKENS"}[finish],
                            "content": {"parts": [{"text": "hidden", "thought": True},
                                                  {"text": reply}]}}],
            "usageMetadata": {"promptTokenCount": 11, "candidatesTokenCount": 7}})

    def ollama_chat(self, body):
        text = body["messages"][-1]["content"]
        if self.special(text):
            return
        reply, finish = self.answer(text, body.get("format"))
        res = {"model": body["model"], "message": {"role": "assistant", "content": reply},
               "done_reason": finish, "prompt_eval_count": 11, "eval_count": 7}
        if directive(text, "EMPTY") is not None:
            del res["message"]
        self.send(200, res)

    def transcription(self, raw):
        boundary = re.search(r"boundary=(.+)", self.headers["Content-Type"]).group(1).encode()
        form = {}
        for part in raw.split(b"--" + boundary)[1:-1]:
            head, _, value = part.strip(b"\r\n").partition(b"\r\n\r\n")
            name = re.search(rb'name="([^"]+)"', head).group(1).decode()
            filename = re.search(rb'filename="([^"]+)"', head)
            form[name] = value.decode("latin-1")
            if filename:
                form["filename"] = filename.group(1).decode()
                form["file_type"] = re.search(rb"Content-Type: (\S+)", head).group(1).decode()
        self.capture(form)
        if self.special(form.get("file", "")):
            return
        res = {"text": "Hello world", "duration": 3.2}
        if form["response_format"] == "json":
            del res["duration"]
        if form.get("timestamp_granularities[]") == "word":
            res["words"] = [{"word": "Hello", "start": 0.0, "end": 0.5},
                            {"word": "world", "start": 0.5, "end": 1.1}]
        if form["response_format"] == "diarized_json":
            res["segments"] = [
                {"speaker": "B", "text": "Hello", "start": 0.0, "end": 0.5},
                {"speaker": "A", "text": "Hi", "start": 0.5, "end": 1.1},
                {"speaker": "B", "text": "Bye", "start": 1.1, "end": 2}]
        self.send(200, res)


def main():
    global CAPTURE
    ap = argparse.ArgumentParser(description="Mock LLM server")
    ap.add_argument("--port", type=int, default=0, help="0 picks a free port")
    ap.add_argument("--port-file", help="write the port number to this file")
    ap.add_argument("--capture", help="append each request to this file as JSON lines")
    args = ap.parse_args()
    CAPTURE = args.capture
    if CAPTURE:
        open(CAPTURE, "w").close()
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    server.daemon_threads = True
    if args.port_file:
        with open(args.port_file, "w") as f:
            f.write(str(server.server_port))
    print(f"mock LLM on http://127.0.0.1:{server.server_port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
