from __future__ import annotations

import builtins
import os
import re
import shutil
import sys
from datetime import datetime
from pathlib import Path
from typing import Iterable


PRETTY_ENABLED = os.getenv("FISHERIES_PRETTY_LOGS", "1").lower() not in ("0", "false", "off", "no")
COLOR_ENABLED = PRETTY_ENABLED and os.getenv("NO_COLOR", "") == "" and (
    os.getenv("FISHERIES_FORCE_COLOR", "").lower() in ("1", "true", "yes", "on")
    or sys.stdout.isatty()
    or os.name == "nt"
)

COMPETITION_TEXT = "9th AI for Design & Design for AI!"
PROJECT_TEXT = "Fisheries Smart RAS Monitor"
LOGO_ASSET = Path(__file__).resolve().parents[1] / "docs" / "assets" / "competition_logo.png"

RESET = "\033[0m"
DIM = "\033[2m"
BOLD = "\033[1m"
CYAN = "\033[36m"
BLUE = "\033[34m"
GREEN = "\033[32m"
YELLOW = "\033[33m"
RED = "\033[31m"
MAGENTA = "\033[35m"
WHITE = "\033[37m"


def _paint(text: str, color: str) -> str:
    if not COLOR_ENABLED:
        return text
    return f"{color}{text}{RESET}"


def _term_width(default: int = 92) -> int:
    width = shutil.get_terminal_size((default, 24)).columns
    return max(72, min(width, 112))


def _original_print(*args, **kwargs) -> None:
    printer = getattr(builtins, "_fisheries_original_print", builtins.print)
    printer(*args, **kwargs)


def print_startup_banner(
    title: str,
    subtitle: str = "",
    fields: Iterable[tuple[str, object]] | None = None,
) -> None:
    if not PRETTY_ENABLED:
        return

    width = _term_width()
    inner = width - 4
    border = "+" + "-" * (width - 2) + "+"
    logo = f"{COMPETITION_TEXT} | {PROJECT_TEXT}"
    asset = f"Logo asset: {LOGO_ASSET}" if LOGO_ASSET.exists() else "Logo asset: not found"

    def row(text: str = "") -> str:
        clipped = text[:inner]
        return "| " + clipped.ljust(inner) + " |"

    _original_print()
    _original_print(_paint(border, CYAN))
    _original_print(_paint(row(logo), BOLD + CYAN if COLOR_ENABLED else ""))
    _original_print(row(title))
    if subtitle:
        _original_print(_paint(row(subtitle), DIM if COLOR_ENABLED else ""))
    _original_print(_paint(row(asset), DIM if COLOR_ENABLED else ""))
    if fields:
        _original_print(_paint("|" + "-" * (width - 2) + "|", CYAN))
        for key, value in fields:
            _original_print(row(f"{key:<16} {value}"))
    _original_print(_paint(border, CYAN))
    _original_print()


def print_section(title: str) -> None:
    width = min(_term_width(), 80)
    _original_print()
    _original_print(_paint("-" * width, CYAN))
    _original_print(_paint(title, BOLD + WHITE if COLOR_ENABLED else ""))
    _original_print(_paint("-" * width, CYAN))


def print_kv(key: str, value: object) -> None:
    _original_print(f"  {_paint(key + ':', CYAN):<24} {value}")


def print_result(name: str, ok: bool, detail: str = "") -> None:
    label = "PASS" if ok else "FAIL"
    color = GREEN if ok else RED
    suffix = f"  {detail}" if detail else ""
    _original_print(f"  {_paint('[' + label + ']', color)} {name}{suffix}")


def _infer_level(tag: str, body: str) -> tuple[str, str]:
    value = f"{tag} {body}".lower()
    if any(word in value for word in ("error", "fail", "failed", "exception", "invalid json", "refused")):
        return "ERROR", RED
    if any(word in value for word in ("warn", "warning", "ignored", "skip", "dropped", "disconnect")):
        return "WARN", YELLOW
    if "latency" in value or "fps" in value or "bytes=" in value or "chunk" in value:
        return "METRIC", MAGENTA
    if any(word in value for word in ("connected", "listening", "started", "ready", "open http")):
        return "READY", GREEN
    return "INFO", BLUE


def _format_one_line(text: str, stderr: bool = False) -> str:
    if not PRETTY_ENABLED:
        return text
    match = re.match(r"^\[([^\]]{1,32})\]\s*(.*)$", text)
    if not match:
        return text

    tag = match.group(1).strip()
    body = match.group(2).strip()
    level, color = _infer_level(tag, body)
    if stderr and level == "INFO":
        level, color = "ERROR", RED

    ts = datetime.now().strftime("%H:%M:%S")
    tag_text = _paint(f"{tag.upper():<10}", CYAN)
    level_text = _paint(f"{level:<6}", color)
    return f"{_paint(ts, DIM)} {tag_text} {level_text} {body}"


def install_pretty_print() -> None:
    if not PRETTY_ENABLED:
        return
    if getattr(builtins.print, "_fisheries_pretty", False):
        return

    builtins._fisheries_original_print = builtins.print
    original = builtins.print

    def pretty_print(*args, **kwargs) -> None:
        sep = kwargs.get("sep", " ")
        end = kwargs.get("end", "\n")
        file = kwargs.get("file", sys.stdout)
        flush = kwargs.get("flush", False)

        if len(args) == 1 and isinstance(args[0], str) and sep == " " and end == "\n":
            text = args[0]
            if "\n" in text:
                text = "\n".join(_format_one_line(line, file is sys.stderr) for line in text.splitlines())
            else:
                text = _format_one_line(text, file is sys.stderr)
            original(text, sep=sep, end=end, file=file, flush=flush)
            return

        original(*args, **kwargs)

    pretty_print._fisheries_pretty = True  # type: ignore[attr-defined]
    builtins.print = pretty_print
