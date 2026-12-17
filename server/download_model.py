#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Download the local Whisper model required by server_ai.py."""

from pathlib import Path

from faster_whisper import WhisperModel


def main() -> None:
    model_dir = Path(__file__).resolve().parent / "models" / "faster-whisper-small"
    model_dir.mkdir(parents=True, exist_ok=True)
    print(f"Downloading faster-whisper small to {model_dir} ...")
    WhisperModel(
        "small",
        device="cpu",
        compute_type="int8",
        download_root=str(model_dir),
    )
    print("Whisper model ready.")


if __name__ == "__main__":
    main()
