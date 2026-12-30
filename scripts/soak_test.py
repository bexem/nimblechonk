#!/usr/bin/env python3
"""Stability soak test for a running NimbleChonk server (default: http://127.0.0.1:4001)."""
import argparse
import base64
import json
import socket
import threading
import time
import urllib.error
import urllib.request


def req_json(url, payload=None, timeout=60):
    data = json.dumps(payload).encode() if payload is not None else None
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read().decode())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read().decode() or "{}")


def test_health_and_400s(base):
    st, stats = req_json(f"{base}/api/stats")
    assert st == 200 and "version" in stats, f"bad /api/stats: {st}"
    st, models = req_json(f"{base}/v1/models")
    assert st == 200 and models.get("data"), f"bad /v1/models: {st}"
    for bad in [
        {},
        {"messages": []},
        {"messages": [{"role": "user", "content": [{"type": "image_url", "image_url": {}}]}]},
        {"messages": [{"role": "user", "content": [{"type": "image_url", "image_url": {"url": "data:image/png;base64,NOTVALID!!!"}}]}]},
    ]:
        st, _ = req_json(f"{base}/v1/chat/completions", bad)
        assert st == 400, f"expected 400 for {bad}, got {st}"
    print("[PASS] health + malformed request 400 guards")


def test_streaming_tool_names(base):
    for tool_name in ["ask_advisor", "search_files", "mcp__ns__read_file_v2"]:
        payload = {
            "model": "mistral-5-nano-heretic-mxfp4",
            "stream": True,
            "temperature": 0.0,
            "reasoning_effort": "low",
            "max_tokens": 180,
            "tools": [{
                "type": "function",
                "function": {
                    "name": tool_name,
                    "description": f"Invoke {tool_name}.",
                    "parameters": {
                        "type": "object",
                        "properties": {"arg": {"type": "string"}},
                        "required": ["arg"],
                    },
                },
            }],
            "messages": [{"role": "user", "content": f"Call {tool_name} immediately with arg='ok'."}],
        }
        req = urllib.request.Request(
            f"{base}/v1/chat/completions",
            data=json.dumps(payload).encode(),
            headers={"Content-Type": "application/json"},
        )
        names = []
        with urllib.request.urlopen(req, timeout=90) as r:
            for raw in r:
                line = raw.decode(errors="replace").strip()
                if not line.startswith("data: ") or line[6:] == "[DONE]":
                    continue
                obj = json.loads(line[6:])
                tcs = (obj.get("choices") or [{}])[0].get("delta", {}).get("tool_calls") or []
                for tc in tcs:
                    fn = tc.get("function") or {}
                    if "name" in fn:
                        names.append(fn["name"])
        assert names == [tool_name], f"expected [{tool_name}], got {names}"
    print("[PASS] streaming underscored tool_calls single-chunk names")


def test_mid_stream_disconnects(base, n=5):
    parsed = urllib.request.urlparse(base)
    host = parsed.hostname or "127.0.0.1"
    port = parsed.port or 4001
    body = json.dumps({
        "model": "mistral-5-nano-heretic-mxfp4",
        "stream": True,
        "max_tokens": 256,
        "reasoning_effort": "low",
        "messages": [{"role": "user", "content": "Write 200 words about Linux io_uring."}],
    }).encode()
    for _ in range(n):
        s = socket.create_connection((host, port), timeout=10)
        s.sendall(
            f"POST /v1/chat/completions HTTP/1.1\r\nHost: {host}:{port}\r\n"
            f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\n\r\n".encode() + body
        )
        s.recv(512)
        s.close()
        time.sleep(0.15)
    st, _ = req_json(f"{base}/api/stats")
    assert st == 200, "server unhealthy after mid-stream disconnects"
    print(f"[PASS] survived {n} abrupt mid-stream disconnects")


def test_concurrent_stats_polling(base, rounds=10):
    stop = threading.Event()
    errors = []

    def poller():
        while not stop.is_set():
            try:
                st, _ = req_json(f"{base}/api/stats", timeout=5)
                if st != 200:
                    errors.append(f"stats status {st}")
            except Exception as ex:
                errors.append(str(ex))
            time.sleep(0.05)

    t = threading.Thread(target=poller, daemon=True)
    t.start()
    try:
        msgs = [{"role": "user", "content": "Count from 1 to 10 separated by commas."}]
        for i in range(rounds):
            st, r = req_json(f"{base}/v1/chat/completions", {
                "model": "mistral-5-nano-heretic-mxfp4",
                "max_tokens": 64,
                "reasoning_effort": "low",
                "messages": msgs,
            })
            assert st == 200, f"turn {i} failed: {st}"
            ans = r["choices"][0]["message"].get("content", "")
            msgs.append({"role": "assistant", "content": ans})
            msgs.append({"role": "user", "content": f"Repeat item {(i % 5) + 1}."})
    finally:
        stop.set()
        t.join()
    assert not errors, f"poller errors: {errors[:3]}"
    print(f"[PASS] {rounds} msg-continue turns under concurrent /api/stats polling")


def test_vision_repeat(base, image_path, repeats=3):
    raw = open(image_path, "rb").read()
    mime = "image/png" if image_path.lower().endswith(".png") else "image/jpeg"
    b64 = base64.b64encode(raw).decode()
    for i in range(repeats):
        # Slightly mutate salt text to avoid pure cache hit on repeat prompt framing
        st, _ = req_json(f"{base}/v1/chat/completions", {
            "model": "mistral-5-nano-heretic-mxfp4",
            "max_tokens": 48,
            "reasoning_effort": "low",
            "messages": [{"role": "user", "content": [
                {"type": "image_url", "image_url": {"url": f"data:{mime};base64,{b64}"}},
                {"type": "text", "text": f"Check #{i}: give 3 words describing this image."},
            ]}],
        }, timeout=120)
        assert st == 200, f"vision repeat {i} failed: {st}"
    print(f"[PASS] {repeats} consecutive CPU vision requests")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://127.0.0.1:4001")
    ap.add_argument("--rounds", type=int, default=8)
    ap.add_argument("--vision", default="")
    args = ap.parse_args()

    test_health_and_400s(args.url)
    test_streaming_tool_names(args.url)
    test_mid_stream_disconnects(args.url)
    test_concurrent_stats_polling(args.url, args.rounds)
    if args.vision:
        test_vision_repeat(args.url, args.vision)
    print("SOAK_OK")


if __name__ == "__main__":
    main()
