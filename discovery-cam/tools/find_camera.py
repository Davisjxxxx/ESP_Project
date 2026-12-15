#!/usr/bin/env python3
"""Find one Discovery Cam from its home laptop. The key never goes in a URL."""
import argparse
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import httpx

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "backend"))
from app import config  # noqa: E402


def call(action):
    port = int(os.getenv("DISCOVERY_CAM_PORT", "8000"))
    method = "GET" if action == "status" else "POST"
    response = httpx.request(method, f"http://127.0.0.1:{port}/locator/{action}",
                             headers={"X-Device-Key": config.DEVICE_KEY}, timeout=2, trust_env=False)
    response.raise_for_status()
    return response.json()


def describe(info):
    state, left, age = info["state"], info["seconds"], info["last_seen_s"]
    recent = age is not None and age < 12
    contact = "No check-in yet" if age is None else f"Camera last checked in {age}s ago"
    if state == "waiting":
        return f"Waiting for camera · {left}s", contact
    if state == "ringing":
        return (f"Playing sound · {left}s" if recent else "Lost contact while ringing"), contact
    if state == "stopping":
        return "Waiting for silence", contact
    if state == "speaker_error":
        return "Check the speaker", "The camera could not play the sound."
    if state == "expired":
        return "Request expired", contact
    if not recent:
        return "Waiting for camera", contact
    return ("Sound stopped" if state == "stopped" else "Camera online"), contact


def window():
    import tkinter as tk

    root = tk.Tk()
    root.title("Find Discovery Cam")
    root.resizable(False, False)
    bg, ink, green = "#f4f7f6", "#173334", "#09675b"
    root.configure(bg=bg, padx=28, pady=24)
    def label(value, size, color, bold=False):
        w = tk.Label(root, text=value, bg=bg, fg=color, anchor="w", justify="left",
                     font=("DejaVu Sans", size, "bold" if bold else "normal"))
        w.pack(fill="x")
        return w

    label("DISCOVERY CAM    /    HOME WI-FI", 10, green, True)
    status = label("Checking camera…", 19, ink, True)
    detail = label("Connecting to the home server", 11, "#4d6563")
    buttons = tk.Frame(root, bg=bg)
    buttons.pack(fill="x", pady=22)
    buttons.columnconfigure((0, 1), weight=1, uniform="buttons")
    worker = ThreadPoolExecutor(max_workers=1)
    future = None
    def send(action):
        nonlocal future
        if future and action == "status":
            return
        future = worker.submit(call, action)
        if action != "status":
            status.configure(text="Sending request…")

    def start_server():
        subprocess.Popen([str(ROOT / "tools/run_server.sh")], cwd=ROOT,
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True)
        start.pack_forget()
        status.configure(text="Starting home server…")

    def button(parent, name, command, color, fg):
        return tk.Button(parent, text=name, command=command, bg=color, fg=fg, activebackground="#bfdad5",
                         activeforeground=ink, relief="flat", cursor="hand2", bd=0, padx=14, pady=14,
                         font=("DejaVu Sans", 13, "bold"))

    ring = button(buttons, "Play sound", lambda: send("ring"), green, "white")
    stop = button(buttons, "Stop sound", lambda: send("stop"), "#dfeae7", ink)
    ring.grid(row=0, column=0, sticky="ew", padx=(0, 6))
    stop.grid(row=0, column=1, sticky="ew", padx=(6, 0))
    start = button(root, "Start home server", start_server, "#dfeae7", ink)
    label("Three notes repeat for up to 30 seconds.\nTap Stop sound or press BOOT on the camera.", 10, "#4d6563")

    def refresh():
        nonlocal future
        if future and future.done():
            connected = False
            try:
                info = future.result()
                title, note = describe(info)
                connected = True
                start.pack_forget()
            except httpx.ConnectError:
                title, note = "Home server offline", "Start the server, then play the sound."
                start.pack(fill="x", pady=(14, 0))
            except (httpx.HTTPError, KeyError, ValueError):
                title, note = "Server unavailable", "Check the server, port and device key."
            status.configure(text=title)
            detail.configure(text=note)
            ring.configure(state="normal" if connected else "disabled")
            stop.configure(state="normal" if connected else "disabled")
            future = None
        root.after(150, refresh)

    def poll():
        send("status")
        root.after(1000, poll)

    poll()
    refresh()
    root.mainloop()
    worker.shutdown(wait=False, cancel_futures=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", nargs="?", choices=["ring", "stop", "status"])
    action = parser.parse_args().action
    if not action:
        window()
    else:
        try:
            print(json.dumps(call(action)))
        except httpx.HTTPError:
            sys.exit("Could not reach the Discovery Cam locator. Check tools/run_server.sh.")
