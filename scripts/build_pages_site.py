#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Build the static GitHub Pages site for the C3M1 Optical Firmware & LUT Transmitter.

Outputs into --out-dir (default: dist/):
  - index.html              (copied from tools/c3m1_optical_tx.html)
  - .nojekyll               (disables Jekyll processing on GitHub Pages)
  - manifest.json           (firmware releases + bundled LUT catalog & built-in metadata)
  - luts/*.c3f              (validated bundled .c3f LUTs for same-origin fetch)
  - releases/<tag>/*.c3fw   (validated release .c3fw packages mirrored for same-origin fetch)

Zero third-party dependencies (pure Python 3.9+ stdlib).
"""

import argparse
import datetime
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
import zipfile
import zlib
from typing import Any, Dict, List, Optional, Tuple

FW_PKG_MAGIC = 0x57463343  # "C3FW"
FW_PKG_HDR_SIZE = 64

C3F_MAGIC = b"C3F1"
C3F_VERSION = 1
C3F_GRID = 9
C3F_MONO_GRID = 1
C3F_FLAG_MONO = 0x01
C3F_FILE_SIZE = 2224
C3F_MONO_FILE_SIZE = 292

# Curated catalog metadata for bundled luts/*.c3f.
# NOTE: Repo filenames luts/candy.c3f (classic v1) and luts/candy_2.c3f (v2)
# are intentionally kept untouched while mapping accurately to in-camera COLOR STYLE names.
LUT_CATALOG: Dict[str, Dict[str, Any]] = {
    "p400.c3f": {
        "order": 10,
        "wb_hint": "AUTO / 5500K",
        "is_film_inspired": True,
        "summary_en": "Portrait Negative 400 look: warm skin tones, gentle highlights, soft greens (procedural film-style color grade).",
        "summary_zh": "人像负片 400 风格：肤色暖润、高光柔和、绿色清淡（参数化胶片风格调色）。",
        "builtin": None,
    },
    "p400plus.c3f": {
        "order": 20,
        "wb_hint": "AUTO / 5500K",
        "is_film_inspired": True,
        "summary_en": "Airy +1 EV overexposed take on P400 with lifted shadows and low-contrast highlights.",
        "summary_zh": "空气感过曝版 P400：暗部更亮、反差更轻，偏柔和日系高调。",
        "builtin": None,
    },
    "g200.c3f": {
        "order": 30,
        "wb_hint": "5500K / AUTO",
        "is_film_inspired": True,
        "summary_en": "Warm Negative 200 look: sunny golden warmth, amber highlights, clean shadows (procedural film-style color grade).",
        "summary_zh": "暖调负片 200 风格：阳光暖黄、高光偏琥珀、暗部干净（参数化胶片风格调色）。",
        "builtin": None,
    },
    "g200v.c3f": {
        "order": 40,
        "wb_hint": "5500K / AUTO",
        "is_film_inspired": True,
        "summary_en": "Vintage take on G200 with slightly cool, faded shadows and softer contrast.",
        "summary_zh": "怀旧版 G200：暗部略微发青退色，整体更柔和复古。",
        "builtin": None,
    },
    "c800.c3f": {
        "order": 50,
        "wb_hint": "3200K / AUTO",
        "is_film_inspired": True,
        "summary_en": "Tungsten Cinema 800T night look: cool teal shadows, warm amber highlights for neon and tungsten lighting.",
        "summary_zh": "钨丝灯电影 800T 夜景风格：暗部青蓝、高光暖黄，适合夜拍霓虹和钨丝灯。",
        "builtin": None,
    },
    "silver.c3f": {
        "order": 60,
        "wb_hint": "AUTO",
        "is_film_inspired": False,
        "summary_en": "Orange #21 silver-gelatin monochrome: darker skies, brighter skin, native 1D mono pipeline.",
        "summary_zh": "橙镜 #21 银盐黑白：压暗天空、提亮肤色，走单通道黑白管线。",
        "builtin": None,
    },
    "candy_2.c3f": {
        "order": 110,
        "wb_hint": "AUTO / 5500K",
        "is_film_inspired": False,
        "summary_en": "Updated pastel candy look with natural skin protection, soft highlights, and clean skies.",
        "summary_zh": "新版糖果色：保护肤色不发粉，高光淡粉、天空干净。",
        "builtin": {
            "since": "v0.2.6",
            "mode_en": "CANDY",
            "mode_zh": "糖果色",
            "hud": "CND",
            "note_en": "Already built in since v0.2.6 (same as CANDY) — no need to send it.",
            "note_zh": "v0.2.6 起机内已有，和内置「糖果色」一模一样，不用重复传。",
        },
    },
    "candy.c3f": {
        "order": 120,
        "wb_hint": "AUTO / 5500K",
        "is_film_inspired": False,
        "summary_en": "Original rosy pastel candy look with gentle highlight bloom.",
        "summary_zh": "初版经典糖果色：整体更偏粉润柔光。",
        "builtin": {
            "since": "v0.2.5",
            "mode_en": "CANDY 2 (CANDY on v0.2.5)",
            "mode_zh": "糖果色 2（v0.2.5 为糖果色）",
            "hud": "CND2",
            "note_en": "Built in as CANDY on v0.2.5 and CANDY 2 since v0.2.6 — no need to send it.",
            "note_zh": "v0.2.5 里是内置「糖果色」，v0.2.6 起改叫「糖果色 2」，不用重复传。",
        },
    },
    "clear_s.c3f": {
        "order": 130,
        "wb_hint": "AUTO / 5500K",
        "is_film_inspired": False,
        "summary_en": "Airy, crisp translucent look with clean whites and open shadows.",
        "summary_zh": "日系清透风：暗部通透不闷，画面轻盈明亮。",
        "builtin": {
            "since": "v0.2.6",
            "mode_en": "CLEAR",
            "mode_zh": "清透",
            "hud": "CLR",
            "note_en": "Already built in since v0.2.6 (same as CLEAR) — no need to send it.",
            "note_zh": "v0.2.6 起机内已有，和内置「清透」一模一样，不用重复传。",
        },
    },
    "ink_bw.c3f": {
        "order": 140,
        "wb_hint": "AUTO",
        "is_film_inspired": False,
        "summary_en": "Punchy high-contrast street monochrome with dark skies, deep blacks, and crisp whites.",
        "summary_zh": "硬派高反差街拍黑白：深黑脆白、压暗蓝天，走单通道黑白管线。",
        "builtin": {
            "since": "v0.2.5",
            "mode_en": "B&W HC",
            "mode_zh": "高反差黑白",
            "hud": "BW+",
            "note_en": "Already built in since v0.2.5 (same as B&W HC) — no need to send it.",
            "note_zh": "v0.2.5 起机内已有，和内置「高反差黑白」一模一样，不用重复传。",
        },
    },
}


def sanitize_optical_rx_name(name: str) -> str:
    """Match Core/Src/main.c Optical RX LUT destination filename sanitization."""
    out = []
    for ch in name[:16]:
        if ("A" <= ch <= "Z") or ("a" <= ch <= "z") or ("0" <= ch <= "9") or ch in ("_", "-"):
            out.append(ch)
            if len(out) == 8:
                break
    return "".join(out) or "OPT_LUT"


def parse_and_validate_c3f(blob: bytes, src_label: str) -> Dict[str, Any]:
    if len(blob) not in (C3F_FILE_SIZE, C3F_MONO_FILE_SIZE):
        raise ValueError(f"{src_label}: invalid .c3f size {len(blob)}")
    magic, ver, grid, flags, _res0, name_raw, res8 = struct.unpack("<4sBBBB16s8s", blob[:32])
    crc_file = struct.unpack("<I", blob[-4:])[0]
    crc_calc = zlib.crc32(blob[:-4]) & 0xFFFFFFFF
    if magic != C3F_MAGIC or ver != C3F_VERSION:
        raise ValueError(f"{src_label}: invalid C3F1 header magic={magic!r} ver={ver}")
    if crc_file != crc_calc:
        raise ValueError(f"{src_label}: CRC32 mismatch file=0x{crc_file:08X} calc=0x{crc_calc:08X}")
    name = name_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace").strip()

    info: Dict[str, Any] = {
        "name": name,
        "grid": grid,
        "flags": flags,
        "size": len(blob),
        "crc32": f"0x{crc_file:08X}",
        "sha256": hashlib.sha256(blob).hexdigest(),
        "optical_rx_path": f"0:LUTS/{sanitize_optical_rx_name(name)}.c3f",
    }
    if len(blob) == C3F_FILE_SIZE:
        if grid != C3F_GRID:
            raise ValueError(f"{src_label}: expected 3D grid=9, got {grid}")
        info["kind"] = "color3d"
    else:
        wr, wg, wb, _ = struct.unpack("<HHH2s", res8)
        if grid != C3F_MONO_GRID or (flags & C3F_FLAG_MONO) == 0 or (wr + wg + wb) != 256:
            raise ValueError(f"{src_label}: invalid mono header grid={grid} flags=0x{flags:02X} w=({wr},{wg},{wb})")
        info["kind"] = "mono1d"
        info["mono_weights"] = [wr, wg, wb]
    return info


def parse_and_validate_c3fw(blob: bytes, src_label: str) -> Dict[str, Any]:
    if len(blob) < FW_PKG_HDR_SIZE + 256:
        raise ValueError(f"{src_label}: .c3fw too small ({len(blob)} B)")
    (
        magic,
        pkg_ver,
        target_addr,
        payload_size,
        payload_crc,
        min_maj,
        min_min,
        fw_ver_raw,
        git_raw,
        _reserved,
        hdr_crc,
    ) = struct.unpack("<IIIIIHH16s16sII", blob[:FW_PKG_HDR_SIZE])

    if magic != FW_PKG_MAGIC:
        raise ValueError(f"{src_label}: bad C3FW magic 0x{magic:08X}")
    calc_hdr_crc = zlib.crc32(blob[: FW_PKG_HDR_SIZE - 4]) & 0xFFFFFFFF
    if hdr_crc != calc_hdr_crc:
        raise ValueError(f"{src_label}: header CRC32 mismatch 0x{hdr_crc:08X} != 0x{calc_hdr_crc:08X}")
    payload = blob[FW_PKG_HDR_SIZE:]
    if len(payload) != payload_size:
        raise ValueError(f"{src_label}: payload size mismatch header={payload_size} actual={len(payload)}")
    calc_pay_crc = zlib.crc32(payload) & 0xFFFFFFFF
    if payload_crc != calc_pay_crc:
        raise ValueError(f"{src_label}: payload CRC32 mismatch 0x{payload_crc:08X} != 0x{calc_pay_crc:08X}")

    fw_version = fw_ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace").strip()
    git_hash = git_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace").strip()
    return {
        "pkg_ver": pkg_ver,
        "target_addr": f"0x{target_addr:08X}",
        "size": len(blob),
        "payload_size": payload_size,
        "payload_crc32": f"0x{payload_crc:08X}",
        "sha256": hashlib.sha256(blob).hexdigest(),
        "fw_version": fw_version,
        "git_hash": git_hash,
        "min_bl": f"{min_maj}.{min_min}",
    }


def semver_sort_key(tag: str) -> Tuple[int, int, int, str]:
    m = re.match(r"^v?(\d+)\.(\d+)\.(\d+)(.*)$", tag.strip())
    if m:
        return (int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4))
    return (0, 0, 0, tag)


def safe_path_segment(value: str) -> str:
    cleaned = re.sub(r"[^A-Za-z0-9._-]+", "_", value.strip())
    cleaned = cleaned.strip(".")
    if not cleaned or cleaned in (".", ".."):
        raise ValueError(f"Unsafe path segment: {value!r}")
    return cleaned


class _CrossHostStripAuthRedirect(urllib.request.HTTPRedirectHandler):
    """Strip GitHub auth/API headers when redirecting asset or artifact downloads to CDN/Blob."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        new_req = super().redirect_request(req, fp, code, msg, headers, newurl)
        if new_req is None:
            return None
        old_host = urllib.parse.urlparse(req.full_url).hostname or ""
        new_host = urllib.parse.urlparse(newurl).hostname or ""
        if old_host.lower() != new_host.lower():
            return urllib.request.Request(
                new_req.full_url,
                headers={"User-Agent": "c3m1-pages-builder/1.0"},
                origin_req_host=new_req.origin_req_host,
                unverifiable=True,
            )
        return new_req


_URL_OPENER = urllib.request.build_opener(_CrossHostStripAuthRedirect())


def _fmt_url_error(exc: urllib.error.URLError) -> str:
    if isinstance(exc, urllib.error.HTTPError):
        body = ""
        try:
            body = exc.read().decode("utf-8", errors="replace").strip().replace("\n", " ")[:240]
        except Exception:
            pass
        return f"HTTP {exc.code} {exc.reason}" + (f" ({body})" if body else "")
    return str(exc)


def github_get_json(url: str, token: str) -> Tuple[Any, Dict[str, str]]:
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "c3m1-pages-builder/1.0",
        "X-GitHub-Api-Version": "2022-11-28",
    }
    if token:
        headers["Authorization"] = f"Bearer {token}"
    req = urllib.request.Request(url, headers=headers)
    with _URL_OPENER.open(req, timeout=30) as resp:
        body = resp.read().decode("utf-8")
        resp_headers = {k.lower(): v for k, v in resp.headers.items()}
        return json.loads(body), resp_headers


def github_download_bytes(
    url: str,
    token: str,
    accept: str = "application/octet-stream",
    api_version: bool = False,
) -> bytes:
    headers = {
        "Accept": accept,
        "User-Agent": "c3m1-pages-builder/1.0",
    }
    if api_version:
        headers["X-GitHub-Api-Version"] = "2022-11-28"
    if token:
        headers["Authorization"] = f"Bearer {token}"
    req = urllib.request.Request(url, headers=headers)
    with _URL_OPENER.open(req, timeout=60) as resp:
        return resp.read()


def fetch_github_releases(repo: str, token: str) -> List[Dict[str, Any]]:
    releases: List[Dict[str, Any]] = []
    page = 1
    per_page = 100
    while True:
        url = f"https://api.github.com/repos/{repo}/releases?per_page={per_page}&page={page}"
        batch, _ = github_get_json(url, token)
        if not isinstance(batch, list) or not batch:
            break
        releases.extend(batch)
        if len(batch) < per_page:
            break
        page += 1
    return releases


def fetch_latest_main_dev_firmware(
    repo: str,
    token: str,
    out_dir: pathlib.Path,
    workflow_file: str = "ci.yml",
    branch: str = "main",
) -> Optional[Dict[str, Any]]:
    """Fetch the newest non-expired .c3fw artifact produced by ci.yml on main."""
    if not token:
        print("[pages] Skipping main dev artifact fetch (no GITHUB_TOKEN provided)")
        return None
    runs_url = (
        f"https://api.github.com/repos/{repo}/actions/workflows/{workflow_file}/runs"
        f"?branch={urllib.parse.quote(branch)}&status=success&per_page=10"
    )
    try:
        runs_data, _ = github_get_json(runs_url, token)
    except urllib.error.URLError as exc:
        print(f"[pages] Warning: could not query {workflow_file} runs on {branch}: {_fmt_url_error(exc)}")
        return None

    runs = runs_data.get("workflow_runs") if isinstance(runs_data, dict) else None
    if not isinstance(runs, list):
        return None

    for run in runs:
        if run.get("event") == "pull_request":
            continue
        run_id = run.get("id")
        head_sha = str(run.get("head_sha") or "").strip()
        if not run_id or not head_sha:
            continue
        art_url = f"https://api.github.com/repos/{repo}/actions/runs/{run_id}/artifacts?per_page=20"
        try:
            art_data, _ = github_get_json(art_url, token)
        except urllib.error.URLError as exc:
            print(f"[pages] Warning: could not list artifacts for run {run_id}: {_fmt_url_error(exc)}")
            continue
        artifacts = art_data.get("artifacts") if isinstance(art_data, dict) else None
        if not isinstance(artifacts, list):
            continue

        chosen = None
        for art in artifacts:
            if art.get("expired"):
                continue
            name = str(art.get("name") or "")
            if name.startswith("c3m1-firmware-") or "c3m1-firmware" in name.lower():
                chosen = art
                break
        if not chosen or not chosen.get("archive_download_url"):
            continue

        short_sha = head_sha[:7]
        print(f"[pages] Downloading main dev artifact from run #{run.get('run_number')} ({short_sha}) ...")
        try:
            zip_bytes = github_download_bytes(
                str(chosen["archive_download_url"]),
                token,
                accept="application/vnd.github+json",
                api_version=True,
            )
        except urllib.error.URLError as exc:
            print(f"[pages] Warning: failed to download artifact zip for run {run_id}: {_fmt_url_error(exc)}")
            continue

        c3fw_blob = None
        with zipfile.ZipFile(io.BytesIO(zip_bytes), "r") as zf:
            for member in zf.namelist():
                if member.lower().endswith(".c3fw") and not member.endswith("/"):
                    c3fw_blob = zf.read(member)
                    break
        if not c3fw_blob:
            print(f"[pages] Warning: no .c3fw found inside artifact {chosen.get('name')}")
            continue

        parsed = parse_and_validate_c3fw(c3fw_blob, f"main-dev/{short_sha}")
        rel_dir = out_dir / "releases" / "main-dev"
        rel_dir.mkdir(parents=True, exist_ok=True)
        asset_name = safe_path_segment(f"c3m1_app_main_{short_sha}.c3fw")
        (rel_dir / asset_name).write_bytes(c3fw_blob)

        return {
            "tag": f"main-{short_sha}",
            "name": f"main ({short_sha}, dev)",
            "channel": "dev",
            "is_dev": True,
            "published_at": str(run.get("updated_at") or run.get("created_at") or ""),
            "prerelease": True,
            "filename": asset_name,
            "url": f"releases/main-dev/{asset_name}",
            "html_url": str(run.get("html_url") or f"https://github.com/{repo}/actions/runs/{run_id}"),
            "commit_url": f"https://github.com/{repo}/commit/{head_sha}",
            "size": parsed["size"],
            "payload_size": parsed["payload_size"],
            "payload_crc32": parsed["payload_crc32"],
            "sha256": parsed["sha256"],
            "fw_version": parsed["fw_version"] or f"main-{short_sha}",
            "git_hash": parsed["git_hash"] or short_sha,
            "min_bl": parsed["min_bl"],
        }

    print(f"[pages] Warning: no usable non-expired {workflow_file} .c3fw artifact found on {branch}")
    return None


def pick_c3fw_asset(assets: List[Dict[str, Any]]) -> Optional[Dict[str, Any]]:
    cands = [a for a in assets if str(a.get("name", "")).lower().endswith(".c3fw")]
    if not cands:
        return None
    # Prefer c3m1_app*.c3fw if multiple exist
    cands.sort(key=lambda a: (0 if "c3m1_app" in str(a.get("name", "")).lower() else 1, str(a.get("name", ""))))
    return cands[0]


def collect_luts(repo_root: pathlib.Path, out_dir: pathlib.Path) -> List[Dict[str, Any]]:
    luts_src = repo_root / "luts"
    luts_out = out_dir / "luts"
    luts_out.mkdir(parents=True, exist_ok=True)

    entries: List[Dict[str, Any]] = []
    seen_rx_paths: Dict[str, str] = {}

    for c3f_path in sorted(luts_src.glob("*.c3f")):
        blob = c3f_path.read_bytes()
        parsed = parse_and_validate_c3f(blob, c3f_path.name)
        rx_path = parsed["optical_rx_path"]
        if rx_path.lower() in seen_rx_paths:
            raise ValueError(
                f"Optical RX filename collision: {c3f_path.name} and {seen_rx_paths[rx_path.lower()]} both map to {rx_path}"
            )
        seen_rx_paths[rx_path.lower()] = c3f_path.name

        shutil.copy2(c3f_path, luts_out / c3f_path.name)
        meta = LUT_CATALOG.get(c3f_path.name, {})
        builtin = meta.get("builtin")
        entries.append(
            {
                "id": c3f_path.stem,
                "filename": c3f_path.name,
                "url": f"luts/{c3f_path.name}",
                "name": parsed["name"],
                "optical_rx_path": rx_path,
                "kind": parsed["kind"],
                "grid": parsed["grid"],
                "size": parsed["size"],
                "crc32": parsed["crc32"],
                "sha256": parsed["sha256"],
                "mono_weights": parsed.get("mono_weights"),
                "wb_hint": meta.get("wb_hint", "AUTO"),
                "is_film_inspired": bool(meta.get("is_film_inspired", False)),
                "summary_en": meta.get("summary_en", f"Bundled C3M1 LUT ({parsed['name']})."),
                "summary_zh": meta.get("summary_zh", f"随仓附带 C3M1 滤镜（{parsed['name']}）。"),
                "builtin": builtin,
                "_order": int(meta.get("order", 90 if builtin is None else 190)),
            }
        )

    entries.sort(key=lambda item: (item["_order"], item["filename"]))
    for item in entries:
        item.pop("_order", None)
    return entries


def collect_firmwares(
    repo: str,
    token: str,
    out_dir: pathlib.Path,
    skip_github: bool,
    include_main_dev: bool,
    local_c3fw_paths: List[pathlib.Path],
    local_dev_c3fw_path: Optional[pathlib.Path],
    max_releases: int,
) -> List[Dict[str, Any]]:
    rel_out_root = out_dir / "releases"
    rel_out_root.mkdir(parents=True, exist_ok=True)
    releases_list: List[Dict[str, Any]] = []
    dev_entry: Optional[Dict[str, Any]] = None
    seen_tags = set()

    if not skip_github:
        try:
            releases = fetch_github_releases(repo, token)
        except urllib.error.URLError as exc:
            raise RuntimeError(f"Failed to fetch GitHub releases for {repo}: {exc}") from exc

        # Pre-filter & sort newest-first so --max-releases keeps the N newest .c3fw releases.
        candidates = []
        for rel in releases:
            if rel.get("draft"):
                continue
            tag = str(rel.get("tag_name") or "").strip()
            if not tag:
                continue
            asset = pick_c3fw_asset(rel.get("assets") or [])
            if not asset:
                continue
            candidates.append((rel, tag, asset))

        candidates.sort(
            key=lambda x: (str(x[0].get("published_at") or x[0].get("created_at") or ""), semver_sort_key(x[1])),
            reverse=True,
        )
        if max_releases > 0:
            candidates = candidates[:max_releases]

        for rel, tag, asset in candidates:
            asset_name = safe_path_segment(str(asset.get("name") or f"c3m1_app_{tag}.c3fw"))
            tag_seg = safe_path_segment(tag)
            dl_url = str(asset.get("browser_download_url") or asset.get("url") or "")
            if not dl_url:
                continue

            print(f"[pages] Downloading {tag} -> {asset_name} ...")
            fetch_url = str(asset.get("url") or dl_url) if token else dl_url
            blob = github_download_bytes(fetch_url, token)
            parsed = parse_and_validate_c3fw(blob, f"{tag}/{asset_name}")

            tag_dir = rel_out_root / tag_seg
            tag_dir.mkdir(parents=True, exist_ok=True)
            (tag_dir / asset_name).write_bytes(blob)

            seen_tags.add(tag)
            releases_list.append(
                {
                    "tag": tag,
                    "name": str(rel.get("name") or tag),
                    "channel": "release",
                    "is_dev": False,
                    "published_at": str(rel.get("published_at") or rel.get("created_at") or ""),
                    "prerelease": bool(rel.get("prerelease", False)),
                    "filename": asset_name,
                    "url": f"releases/{tag_seg}/{asset_name}",
                    "html_url": str(rel.get("html_url") or f"https://github.com/{repo}/releases/tag/{tag}"),
                    "size": parsed["size"],
                    "payload_size": parsed["payload_size"],
                    "payload_crc32": parsed["payload_crc32"],
                    "sha256": parsed["sha256"],
                    "fw_version": parsed["fw_version"] or tag,
                    "git_hash": parsed["git_hash"],
                    "min_bl": parsed["min_bl"],
                }
            )

        if include_main_dev:
            dev_entry = fetch_latest_main_dev_firmware(repo, token, out_dir)

    if local_dev_c3fw_path is not None:
        blob = local_dev_c3fw_path.read_bytes()
        parsed = parse_and_validate_c3fw(blob, str(local_dev_c3fw_path))
        short_sha = (parsed["git_hash"] or "dev")[:7]
        rel_dir = rel_out_root / "main-dev"
        rel_dir.mkdir(parents=True, exist_ok=True)
        asset_name = safe_path_segment(f"c3m1_app_main_{short_sha}.c3fw")
        (rel_dir / asset_name).write_bytes(blob)
        mtime = datetime.datetime.fromtimestamp(local_dev_c3fw_path.stat().st_mtime, tz=datetime.timezone.utc)
        dev_entry = {
            "tag": f"main-{short_sha}",
            "name": f"main ({short_sha}, dev)",
            "channel": "dev",
            "is_dev": True,
            "published_at": mtime.strftime("%Y-%m-%dT%H:%M:%SZ"),
            "prerelease": True,
            "filename": asset_name,
            "url": f"releases/main-dev/{asset_name}",
            "html_url": f"https://github.com/{repo}/actions/workflows/ci.yml",
            "size": parsed["size"],
            "payload_size": parsed["payload_size"],
            "payload_crc32": parsed["payload_crc32"],
            "sha256": parsed["sha256"],
            "fw_version": parsed["fw_version"] or f"main-{short_sha}",
            "git_hash": parsed["git_hash"] or short_sha,
            "min_bl": parsed["min_bl"],
        }

    for local_path in local_c3fw_paths:
        blob = local_path.read_bytes()
        parsed = parse_and_validate_c3fw(blob, str(local_path))
        tag = parsed["fw_version"] or local_path.stem
        if tag in seen_tags:
            continue
        tag_seg = safe_path_segment(tag)
        asset_name = safe_path_segment(local_path.name)
        tag_dir = rel_out_root / tag_seg
        tag_dir.mkdir(parents=True, exist_ok=True)
        (tag_dir / asset_name).write_bytes(blob)

        mtime = datetime.datetime.fromtimestamp(local_path.stat().st_mtime, tz=datetime.timezone.utc)
        seen_tags.add(tag)
        releases_list.append(
            {
                "tag": tag,
                "name": f"{tag} (local)",
                "channel": "release",
                "is_dev": False,
                "published_at": mtime.strftime("%Y-%m-%dT%H:%M:%SZ"),
                "prerelease": True,
                "filename": asset_name,
                "url": f"releases/{tag_seg}/{asset_name}",
                "html_url": f"https://github.com/{repo}/releases",
                "size": parsed["size"],
                "payload_size": parsed["payload_size"],
                "payload_crc32": parsed["payload_crc32"],
                "sha256": parsed["sha256"],
                "fw_version": parsed["fw_version"] or tag,
                "git_hash": parsed["git_hash"],
                "min_bl": parsed["min_bl"],
            }
        )

    # Sort tagged releases newest-first by published_at, then semver tag.
    releases_list.sort(
        key=lambda f: (f.get("published_at") or "", semver_sort_key(str(f.get("tag") or ""))),
        reverse=True,
    )

    # Place Latest Release first (safe default), with main (dev) right after it (or first if no releases).
    firmwares: List[Dict[str, Any]] = []
    if releases_list:
        firmwares.append(releases_list[0])
        if dev_entry is not None:
            firmwares.append(dev_entry)
        firmwares.extend(releases_list[1:])
    elif dev_entry is not None:
        firmwares.append(dev_entry)
    return firmwares


def build_site(args: argparse.Namespace) -> int:
    repo_root = pathlib.Path(__file__).resolve().parent.parent
    src_html = repo_root / "tools" / "c3m1_optical_tx.html"
    if not src_html.is_file():
        sys.exit(f"ERROR: Missing source web app: {src_html}")

    out_dir = pathlib.Path(args.out_dir).resolve()
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    shutil.copy2(src_html, out_dir / "index.html")
    (out_dir / ".nojekyll").write_text("", encoding="ascii")

    # Bundle all license & third-party notice files alongside web tool, LUTs, and mirrored .c3fw binaries
    legal_files = [
        (repo_root / "LICENSE", out_dir / "LICENSE"),
        (repo_root / "LICENSE-POLYFORM-NC", out_dir / "LICENSE-POLYFORM-NC"),
        (repo_root / "LICENSE-MULANPUBL", out_dir / "LICENSE-MULANPUBL"),
        (repo_root / "LICENSE-OFL", out_dir / "LICENSE-OFL"),
        (repo_root / "LICENSE-BSD-3-STM32HAL", out_dir / "LICENSE-BSD-3-STM32HAL"),
        (repo_root / "Drivers" / "CMSIS" / "LICENSE.txt", out_dir / "LICENSE-APACHE-2.0-CMSIS.txt"),
        (repo_root / "NOTICE", out_dir / "NOTICE"),
    ]
    for src_f, dst_f in legal_files:
        if not src_f.is_file():
            sys.exit(f"ERROR: Missing required license/notice file: {src_f}")
        shutil.copy2(src_f, dst_f)

    luts = collect_luts(repo_root, out_dir)
    local_c3fw = [pathlib.Path(p).resolve() for p in (args.local_c3fw or [])]
    local_dev_c3fw = pathlib.Path(args.local_dev_c3fw).resolve() if args.local_dev_c3fw else None
    firmwares = collect_firmwares(
        repo=args.repo,
        token=args.token,
        out_dir=out_dir,
        skip_github=args.skip_github,
        include_main_dev=args.include_main_dev,
        local_c3fw_paths=local_c3fw,
        local_dev_c3fw_path=local_dev_c3fw,
        max_releases=args.max_releases,
    )

    owner, _, repo_name = args.repo.partition("/")
    pages_url = f"https://{owner}.github.io/{repo_name}/" if owner and repo_name else ""

    manifest = {
        "schema_version": 1,
        "generated_at": datetime.datetime.now(tz=datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "repo": args.repo,
        "repo_url": f"https://github.com/{args.repo}",
        "pages_url": pages_url,
        "firmwares": firmwares,
        "luts": luts,
    }
    (out_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )

    builtin_count = sum(1 for item in luts if item.get("builtin"))
    print(
        f"[pages] Built site in {out_dir}: "
        f"{len(firmwares)} firmware release(s), {len(luts)} LUT(s) ({builtin_count} built-in equivalent)"
    )
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Build C3M1 Optical TX GitHub Pages static site")
    ap.add_argument("--out-dir", default="dist", help="Output directory (default: dist)")
    ap.add_argument(
        "--repo",
        default=os.environ.get("GITHUB_REPOSITORY", "weilinfox/c3m1-firmware"),
        help="GitHub repository slug owner/name",
    )
    ap.add_argument(
        "--token",
        default=os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN", ""),
        help="GitHub API token (defaults to GITHUB_TOKEN / GH_TOKEN)",
    )
    ap.add_argument(
        "--skip-github",
        action="store_true",
        help="Skip querying GitHub Releases API (offline local build)",
    )
    ap.add_argument(
        "--local-c3fw",
        action="append",
        default=[],
        help="Optional local .c3fw file(s) to include as release entries in manifest.json",
    )
    ap.add_argument(
        "--local-dev-c3fw",
        default="",
        help="Optional local .c3fw file to include as the main (dev) build entry",
    )
    ap.add_argument(
        "--include-main-dev",
        action="store_true",
        help="Fetch the latest successful main branch CI artifact (.c3fw) from ci.yml",
    )
    ap.add_argument(
        "--max-releases",
        type=int,
        default=10,
        help="Maximum newest .c3fw releases to include (0 = unlimited, default: 10)",
    )
    return build_site(ap.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())
