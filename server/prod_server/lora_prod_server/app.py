"""HTTP side: a status page with an upload form, and a small JSON API."""
from __future__ import annotations

import os
import time

from flask import Flask, flash, jsonify, redirect, render_template, request, url_for

from lora_backend.build_image import MAX_APP_IMAGE_SIZE
from lora_backend.ota_protocol import Status

from .serving import ResponderRouter
from .store import FIRMWARE_NAME_MAX_LEN

# Room for the multipart headers and the other form fields around the file.
UPLOAD_OVERHEAD = 64 * 1024
MAX_U32 = 0xFFFFFFFF
MAX_DEVICE_ID = 0xFFFF


def _ago(timestamp: float) -> str:
    return f"{time.time() - timestamp:.0f} s ago"


def _status_name(status: int | None) -> str:
    if status is None:
        return ""
    try:
        return Status(status).name
    except ValueError:  # a status of a newer front unit
        return str(status)


def _parse_int(text: str | None, field: str, maximum: int) -> int:
    try:
        value = int(text or "")
    except ValueError:
        raise ValueError(f"{field} must be a number") from None
    if not 0 <= value <= maximum:
        raise ValueError(f"{field} must be 0..{maximum}")
    return value


def create_app(router: ResponderRouter, link) -> Flask:
    """link: anything with status() -> dict, normally a BackendLink."""
    app = Flask(__name__)
    app.config["MAX_CONTENT_LENGTH"] = MAX_APP_IMAGE_SIZE + UPLOAD_OVERHEAD
    # Only signs the flash messages of the upload form; nothing to keep across restarts.
    app.secret_key = os.urandom(16)

    def assign_from_request(device_id: int) -> str:
        """Assigns the uploaded file under the name given in the form; returns it. Raises ValueError on bad input."""
        upload = request.files.get("file")
        if upload is None or "" == upload.filename:
            raise ValueError("no file uploaded")
        name = (request.form.get("name") or "").strip()
        if not 1 <= len(name) <= FIRMWARE_NAME_MAX_LEN:
            raise ValueError(f"name must be 1..{FIRMWARE_NAME_MAX_LEN} characters")
        ver = _parse_int(request.form.get("ver"), "ver", MAX_U32)
        router.assign(device_id, upload.read(), ver, name)
        return name

    @app.get("/")
    def index():
        return render_template("index.html", link=link.status(), devices=router.snapshot(), ago=_ago,
                               status_name=_status_name, max_ver=MAX_U32, max_device_id=MAX_DEVICE_ID,
                               max_name_len=FIRMWARE_NAME_MAX_LEN)

    @app.post("/upload")
    def upload():
        try:
            device_id = _parse_int(request.form.get("device_id"), "device_id", MAX_DEVICE_ID)
            assign_from_request(device_id)
        except ValueError as exc:
            flash(str(exc))
        return redirect(url_for("index"))

    @app.get("/api/status")
    def status():
        return jsonify(backend=link.status(), devices=router.snapshot())

    @app.post("/api/devices/<int:device_id>/image")
    def assign(device_id: int):
        if device_id > MAX_DEVICE_ID:
            return jsonify(error=f"device_id must be 0..{MAX_DEVICE_ID}"), 400
        try:
            assign_from_request(device_id)
        except ValueError as exc:
            return jsonify(error=str(exc)), 400
        return jsonify(router.snapshot()[device_id]), 201

    @app.delete("/api/devices/<int:device_id>/image")
    def unassign(device_id: int):
        if not router.unassign(device_id):
            return jsonify(error=f"device {device_id} has no image"), 404
        return "", 204

    return app
