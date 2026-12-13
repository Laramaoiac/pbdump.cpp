#!/usr/bin/env python3
"""
pbrender.py — Companion Pillow renderer for pbdump output directories.
Generates:
  1. Per-object & counter animated GIFs (hotspot-aligned, optimize=False so identical frames are preserved)
  2. Animated showcase GIF grids per category
  3. Per-object & counter sprite sheets showing all animations/directions & metadata
  4. 13 category index boards (including Orphan Hidden Images, App Bundle UI, Counters, and Dog Companion)
  5. SHADERS_OVERVIEW_BOARD.png (original GLSL ES code + ink-effect object preview grid)
  6. Visual scene layout blueprint PNGs for every frame (placed instances by layer + offscreen inspector)
"""

from __future__ import annotations

import collections
import glob
import json
import os
import re
import sys
from pathlib import Path
from typing import Dict, List, Tuple

from PIL import Image, ImageDraw, ImageFont

BG = (24, 27, 36, 255)
PANEL = (34, 38, 50, 255)
CELL = (48, 53, 68, 255)
GRID_LINE = (62, 68, 86, 255)
ACCENT = "#ffd34d"
SUB = "#9fc3ff"
MUTED = "#8a93a8"
TEXT = "#eef2fa"


def get_font(sz: int) -> ImageFont.ImageFont:
    return ImageFont.load_default(size=sz)


def sanitize(s: str, fallback: str = "unnamed") -> str:
    out = re.sub(r"[^A-Za-z0-9]+", "_", s).strip("_")
    return out or fallback


def category_of(name: str, obj_type: int) -> str:
    n = name.lower()
    if n.startswith(("player_", "p1_", "p_")):
        return "player_and_weapons"
    if n.startswith("en_"):
        return "enemies_and_bosses"
    if n.startswith("fx_"):
        return "effects_fx"
    if n.startswith(("bg_", "bg0", "layer")):
        return "backgrounds"
    if n.startswith("hud_"):
        return "hud_and_ui"
    if n.startswith("shop_"):
        return "shop_and_economy"
    if n.startswith(("it_", "item_", "food", "bonus_", "tuto")):
        return "items_food_and_bonus"
    if n.startswith(("intro_", "cutscene_", "credits_", "end_")):
        return "intro_cutscenes_credits"
    if obj_type in (5, 6, 7):
        return "hud_and_ui"
    return "system_debug_and_misc"


DOG_OBJECTS = {
    "player_dog",
    "player_dog_gfx",
    "fx_dog_die",
    "en_chest_dog",
    "fx_clac00",
    "fx_impact_giantaxe",
    "fx_takeaxe",
}


class BankCache:
    def __init__(self, bank_dir: Path):
        self.bank_dir = bank_dir
        self._cache: Dict[int, Image.Image] = {}

    def get(self, image_id: int) -> Image.Image | None:
        if image_id in self._cache:
            return self._cache[image_id]
        p = self.bank_dir / f"img_{image_id:04d}.png"
        if not p.exists():
            return None
        im = Image.open(p).convert("RGBA")
        self._cache[image_id] = im
        return im


def build_hotspot_gif(
    frames_meta: List[Tuple[Image.Image, int, int]],
    speed: int,
    out_path: Path,
    max_scale: int = 2,
) -> bool:
    if not frames_meta:
        return False
    L = max(hx for _, hx, _ in frames_meta)
    T = max(hy for _, _, hy in frames_meta)
    R = max(im.width - hx for im, hx, _ in frames_meta)
    B = max(im.height - hy for im, _, hy in frames_meta)
    W = max(1, L + R)
    H = max(1, T + B)
    scale = max_scale if max(W, H) <= 160 else 1
    pil_frames = []
    for im, hx, hy in frames_meta:
        canvas = Image.new("RGBA", (W, H), CELL)
        canvas.alpha_composite(im, (L - hx, T - hy))
        if scale > 1:
            canvas = canvas.resize((W * scale, H * scale), Image.NEAREST)
        pil_frames.append(canvas.convert("P", palette=Image.ADAPTIVE))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    sp = speed if speed > 0 else 40
    duration_ms = max(35, int(round(1000.0 / max(1.0, sp * 0.55))))
    if len(pil_frames) > 1:
        pil_frames[0].save(
            out_path,
            save_all=True,
            append_images=pil_frames[1:],
            duration=duration_ms,
            loop=0,
            disposal=2,
            optimize=False,
        )
    else:
        pil_frames[0].save(out_path)
    return True


def make_object_sheet(
    obj_name: str,
    ink_desc: str,
    anims: Dict[Tuple[int, int], List[Tuple[int, int, int, int, int, int, int, int]]],
    bank: BankCache,
) -> Image.Image:
    # Each anim entry tuple: (iid, w, h, hx, hy, max_speed, repeat, back_to)
    rows = []
    for (a, d), fr in anims.items():
        rows.append((a, d, fr))
    mxd = max(max(w, h) for _, _, fr in rows for _, w, h, *_ in fr)
    scale = 3.0 if mxd <= 40 else (2.0 if mxd <= 128 else (1.0 if mxd <= 420 else 0.5))
    per_row = 10
    label_w = 220
    pad = 8
    layout = []
    y = 84
    W = 920

    for a, d, fr in rows:
        chunks = [fr[i : i + per_row] for i in range(0, len(fr), per_row)]
        for ci, ch in enumerate(chunks):
            hh = max(16, int(max(h for _, _, h, *_ in ch) * scale))
            ww = label_w + sum(max(8, int(w * scale)) + pad for _, w, *_ in ch)
            layout.append((a, d, fr, ci, ch, y, hh))
            y += hh + 30
            W = max(W, ww + pad)

    sheet = Image.new("RGBA", (W, max(160, y + 12)), BG)
    dr = ImageDraw.Draw(sheet)
    dr.text((pad, 12), f"{obj_name}", font=get_font(22), fill=ACCENT)
    sub = f"{len(rows)} anim/dir sequences | scale {scale:g}x"
    if ink_desc:
        sub += f" | {ink_desc}"
    dr.text((pad, 44), sub, font=get_font(12), fill=TEXT)

    for a, d, fr, ci, ch, y0, hh in layout:
        if ci == 0:
            dr.text((pad, y0 + 2), f"anim {a} | dir {d}", font=get_font(14), fill="#ffffff")
            dr.text(
                (pad, y0 + 20),
                f"{len(fr)} fr | spd {fr[0][5]} | rep {fr[0][6]} | back {fr[0][7]}",
                font=get_font(11),
                fill=SUB,
            )
            dr.text(
                (pad, y0 + 35),
                f"{fr[0][1]}x{fr[0][2]} hot({fr[0][3]},{fr[0][4]})",
                font=get_font(11),
                fill=MUTED,
            )
        x = label_w
        for j, (iid, w, h, *_ ) in enumerate(ch):
            im = bank.get(iid)
            bw = max(1, int(w * scale))
            bh = max(1, int(h * scale))
            dr.rectangle([x - 1, y0 - 1, x + bw, y0 + hh], fill=CELL, outline=GRID_LINE)
            if im is not None:
                big = im.resize((bw, bh), Image.NEAREST if scale >= 1 else Image.LANCZOS)
                sheet.alpha_composite(big, (x, y0 + hh - bh))
            dr.text((x, y0 + hh + 2), f"f{ci * per_row + j} (#{iid})", font=get_font(10), fill=MUTED)
            x += bw + pad
    return sheet


def make_index_board(
    title: str,
    subtitle: str,
    items: List[Tuple[str, Image.Image | None, str]],
    out_path: Path,
    cols: int = 10,
    thumb: int = 148,
) -> None:
    if not items:
        return
    rows = (len(items) + cols - 1) // cols
    W = cols * (thumb + 12) + 12
    H = 78 + rows * (thumb + 44) + 12
    sh = Image.new("RGBA", (max(900, W), H), BG)
    dr = ImageDraw.Draw(sh)
    dr.text((12, 12), title, font=get_font(20), fill=ACCENT)
    dr.text((12, 42), subtitle, font=get_font(12), fill=SUB)
    for i, (label, im, meta) in enumerate(items):
        x = 12 + (i % cols) * (thumb + 12)
        y = 74 + (i // cols) * (thumb + 44)
        dr.rectangle([x, y, x + thumb, y + thumb], fill=CELL, outline=GRID_LINE)
        if im is not None:
            t = im.copy()
            t.thumbnail((thumb - 8, thumb - 8), Image.NEAREST if max(im.size) < thumb else Image.LANCZOS)
            sh.alpha_composite(t, (x + (thumb - t.width) // 2, y + (thumb - t.height) // 2))
        dr.text((x, y + thumb + 3), label[:21], font=get_font(11), fill="#ffffff")
        dr.text((x, y + thumb + 18), meta[:24], font=get_font(10), fill=MUTED)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    sh.save(out_path, optimize=True)


def make_showcase_gif(
    title: str,
    entries: List[Tuple[str, List[Tuple[Image.Image, int, int]]]],
    out_path: Path,
    cols: int = 5,
    cell: int = 128,
    nframes: int = 12,
) -> bool:
    if not entries:
        return False
    subset = entries[: cols * 4]
    rows = (len(subset) + cols - 1) // cols
    W = cols * (cell + 10) + 10
    H = 52 + rows * (cell + 28) + 8
    out_frames = []
    for fidx in range(nframes):
        canvas = Image.new("RGBA", (W, H), BG)
        dr = ImageDraw.Draw(canvas)
        dr.text((10, 10), f"{title} ({len(subset)} animated sequences)", font=get_font(18), fill=ACCENT)
        for i, (label, fr) in enumerate(subset):
            x = 10 + (i % cols) * (cell + 10)
            y = 48 + (i // cols) * (cell + 28)
            dr.rectangle([x, y, x + cell, y + cell], fill=CELL, outline=GRID_LINE)
            im, _, _ = fr[fidx % len(fr)]
            t = im.copy()
            t.thumbnail((cell - 10, cell - 10), Image.NEAREST if max(im.size) < cell else Image.LANCZOS)
            canvas.alpha_composite(t, (x + (cell - t.width) // 2, y + (cell - t.height) // 2))
            dr.text((x, y + cell + 3), label[:18], font=get_font(11), fill=TEXT)
        out_frames.append(canvas.convert("P", palette=Image.ADAPTIVE))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_frames[0].save(
        out_path,
        save_all=True,
        append_images=out_frames[1:],
        duration=110,
        loop=0,
        disposal=2,
        optimize=False,
    )
    return True


def render_shader_board(root: Path, sh_data: dict, obj_map: dict, bank: BankCache) -> None:
    glsl_files = sorted(glob.glob(str(root / "shaders/glsl/*.[fv]sh")))
    gd_files = sorted(glob.glob(str(root / "shaders/godot4/*.gdshader")))
    code_lines: List[Tuple[str, str]] = []
    for p in glsl_files + gd_files:
        code_lines.append((f"== {os.path.basename(p)} ==", ACCENT))
        with open(p, encoding="utf-8", errors="replace") as fh:
            for line in fh.read().replace("\t", "  ").splitlines():
                code_lines.append((line[:95], TEXT))
        code_lines.append(("", TEXT))

    ink_objs = sh_data.get("objects_with_effects", [])
    col_h = max(1, (len(code_lines) + 1) // 2)
    cols = 6
    grid_rows = (len(ink_objs) + cols - 1) // cols
    W = 1820
    H = 96 + col_h * 14 + 54 + grid_rows * 204 + 24
    sh = Image.new("RGBA", (W, H), BG)
    dr = ImageDraw.Draw(sh)
    dr.text((12, 12), "ZORBIE - SHADERS & CLICKTEAM INK EFFECTS OVERVIEW (ENGLISH)", font=get_font(22), fill=ACCENT)
    dr.text(
        (12, 42),
        f"OpenGL ES 2.0 Shaders ({len(glsl_files)}) + Godot 4 Ports ({len(gd_files)}) + Static/Runtime Ink Objects ({len(ink_objs)})",
        font=get_font(13),
        fill=SUB,
    )
    dr.text(
        (12, 60),
        "inkEffect 1=Semi-Transparent, 2=INVERT, 9=ADD, 10=MONO (0.3125R+0.5625G+0.125B), 13=Alpha, 0x1000=RGBA Coefficient Tint",
        font=get_font(12),
        fill=MUTED,
    )

    for i, (line, col) in enumerate(code_lines):
        x = 12 if i < col_h else W // 2 + 6
        y = 88 + (i % col_h) * 14
        dr.text((x, y), line, font=get_font(11), fill=col)

    y0 = 88 + col_h * 14 + 24
    dr.text((12, y0), f"Objects with Static Ink Effect or Dynamic Runtime Alpha/RGB Actions ({len(ink_objs)})", font=get_font(18), fill=ACCENT)
    for i, entry in enumerate(ink_objs):
        x = 12 + (i % cols) * 298
        y = y0 + 32 + (i // cols) * 204
        dr.rectangle([x, y, x + 286, y + 138], fill=CELL, outline=GRID_LINE)
        iid = entry.get("base_image_id", -1)
        if iid >= 0:
            im = bank.get(iid)
            if im is not None:
                t = im.copy()
                t.thumbnail((276, 128), Image.NEAREST if max(im.size) < 128 else Image.LANCZOS)
                mode = entry.get("ink_mode", "none")
                param = entry.get("ink_param", 0)
                if "semi_transparent" in mode:
                    alpha_scale = max(0.08, (128 - min(param, 128)) / 128.0)
                    t.putalpha(t.getchannel("A").point(lambda v: int(v * alpha_scale)))
                sh.alpha_composite(t, (x + (286 - t.width) // 2, y + (138 - t.height) // 2))
        name = entry["name"]
        mode_str = f"static: {entry['ink_mode']} ({entry['ink_param_hex']})"
        rt = entry.get("runtime_actions", {})
        rt_str = "rt: " + ", ".join(f"{k}x{v}" for k, v in list(rt.items())[:3]) if rt else ""
        dr.text((x, y + 142), name[:34], font=get_font(12), fill="#ffffff")
        dr.text((x, y + 158), mode_str[:42], font=get_font(10), fill=SUB)
        dr.text((x, y + 172), rt_str[:42], font=get_font(10), fill=MUTED)

    out_p = root / "shaders/SHADERS_OVERVIEW_BOARD.png"
    out_p.parent.mkdir(parents=True, exist_ok=True)
    sh.save(out_p, optimize=True)


def paste_clipped(canvas: Image.Image, fg: Image.Image, dx: int, dy: int) -> None:
    """Composites fg at (dx, dy) onto canvas, strictly clipped to canvas bounds."""
    cw, ch = canvas.size
    if dx >= cw or dy >= ch or dx + fg.width <= 0 or dy + fg.height <= 0:
        return
    sx0 = max(0, -dx)
    sy0 = max(0, -dy)
    sx1 = min(fg.width, cw - dx)
    sy1 = min(fg.height, ch - dy)
    if sx1 <= sx0 or sy1 <= sy0:
        return
    crop = fg.crop((sx0, sy0, sx1, sy1))
    canvas.alpha_composite(crop, (dx + sx0, dy + sy0))


def render_layouts(root: Path, frames_data: List[dict], bank: BankCache) -> None:
    out_dir = root / "layouts"
    out_dir.mkdir(parents=True, exist_ok=True)
    dim_overlays = ("fx_black", "fx_white", "hud_black", "cutscene_flash", "hud_ipad", "fx_border_shadow", "shop_black")
    for fr in frames_data:
        idx = fr["frame_index"]
        slug = fr["slug"]
        fw = max(320, int(fr["width"]))
        fh = max(240, int(fr["height"]))
        scale = 2 if fw <= 480 else 1
        cw, ch = fw * scale, fh * scale
        pad_l = 24
        pad_t = 96
        gap = 28
        sidebar_w = 560
        W = pad_l + cw + gap + cw + gap + sidebar_w
        H = max(pad_t + ch + 40, 860)

        bg_hex = fr.get("background_hex", "#000000")
        canvas = Image.new("RGBA", (W, H), BG)
        dr = ImageDraw.Draw(canvas)
        static_insts = [it for it in fr["instances"] if it.get("spawned_at_start", it["parent_type"] == 0 and it["create_at_start"])]
        templates = [it for it in fr["instances"] if not it.get("spawned_at_start", it["parent_type"] == 0 and it["create_at_start"])]
        ev_spawns = [ev for ev in fr.get("event_spawns", []) if ev.get("parent") == "frame"]

        dr.text(
            (pad_l, 12),
            f"LAYOUT FRAME {idx:02d}: {fr['name']} ({fw}x{fh} @ scale {scale}x)",
            font=get_font(20),
            fill=ACCENT,
        )
        dr.text(
            (pad_l, 40),
            f"Handle {fr['frame_handle']} | BG {bg_hex} | Mvt Base {fr['mvt_timer_base']} Hz | Layers {len(fr['layers'])} | "
            f"Static={len(static_insts)} | Templates={len(templates)} | Frame CreateObject Spawns={len(ev_spawns)} | Events={fr['event_groups_count']}",
            font=get_font(12),
            fill=SUB,
        )

        # Panel A: Clipped Editor Static Instances (parent_type==0 & create_at_start)
        panel_a = Image.new("RGBA", (cw, ch), bg_hex)
        dr_a = ImageDraw.Draw(panel_a)
        for it in sorted(static_insts, key=lambda x: (x["layer"], x["instance_handle"])):
            ix, iy = int(it["x"]), int(it["y"])
            iid = int(it.get("image_id", -1))
            hx, hy = int(it.get("hot_x", 0)), int(it.get("hot_y", 0))
            im = bank.get(iid) if iid >= 0 else None
            if im is not None:
                sim = im.resize((max(1, im.width * scale), max(1, im.height * scale)), Image.NEAREST)
                if not it.get("visible_at_start", True):
                    sim.putalpha(sim.getchannel("A").point(lambda v: int(v * 0.35)))
                paste_clipped(panel_a, sim, (ix - hx) * scale, (iy - hy) * scale)
            else:
                bx, by = ix * scale, iy * scale
                if -40 <= bx <= cw + 40 and -40 <= by <= ch + 40:
                    dr_a.rectangle([bx - 12, by - 7, bx + 12, by + 7], outline="#64d2ff", width=1)
                    dr_a.text((bx - 10, max(2, by - 17)), it["object_name"][:14], font=get_font(9), fill="#64d2ff")

        # Panel B: Clipped Initial + Event-Driven CreateObject(parent="frame") Map
        panel_b = panel_a.copy()
        dr_b = ImageDraw.Draw(panel_b)
        max_ev = 65 if idx in (1, 2, 3) else 120
        for ev in ev_spawns[:max_ev]:
            iid = int(ev.get("image_id", -1))
            im = bank.get(iid) if iid >= 0 else None
            ex, ey = int(ev["x"]), int(ev["y"])
            hx, hy = int(ev.get("hot_x", 0)), int(ev.get("hot_y", 0))
            oname = ev["object_name"]
            if im is not None:
                sim = im.resize((max(1, im.width * scale), max(1, im.height * scale)), Image.NEAREST)
                if oname.lower().startswith(dim_overlays):
                    sim.putalpha(sim.getchannel("A").point(lambda v: int(v * 0.15)))
                paste_clipped(panel_b, sim, (ex - hx) * scale, (ey - hy) * scale)
            mx, my = ex * scale, ey * scale
            if 0 <= mx <= cw and 0 <= my <= ch:
                dr_b.ellipse([mx - 3, my - 3, mx + 3, my + 3], fill="#ffd34d")

        # Guides onto both panels
        vx = ((fw - 320) // 2) * scale
        for p_img, p_dr in ((panel_a, dr_a), (panel_b, dr_b)):
            p_dr.rectangle([vx, 0, vx + 320 * scale - 1, min(fh, 480) * scale - 1], outline="#00ff88", width=2)
            p_dr.text((vx + 6, 6), "320x480 Classic Viewport Guide", font=get_font(11), fill="#00ff88")
            if fh >= 568:
                fy = 415 * scale
                p_dr.line([(0, fy), (cw, fy)], fill="#ff5555", width=2)
                p_dr.text((6, fy - 14), "Hitbox Floor Y=415", font=get_font(11), fill="#ff5555")

        ax, bx_off = pad_l, pad_l + cw + gap
        dr.text((ax, pad_t - 20), f"A. EDITOR INITIAL INSTANCES ({len(static_insts)})", font=get_font(13), fill=ACCENT)
        dr.rectangle([ax - 2, pad_t - 2, ax + cw + 1, pad_t + ch + 1], outline="#ffd34d", width=2)
        canvas.alpha_composite(panel_a, (ax, pad_t))

        dr.text((bx_off, pad_t - 20), f"B. EVENT CreateObject SPAWNS (showing {min(len(ev_spawns), max_ev)}/{len(ev_spawns)})", font=get_font(13), fill=ACCENT)
        dr.rectangle([bx_off - 2, pad_t - 2, bx_off + cw + 1, pad_t + ch + 1], outline="#ffd34d", width=2)
        canvas.alpha_composite(panel_b, (bx_off, pad_t))

        # Panel C: Right Sidebar (Layers + Template Thumbnail Palette)
        sx = bx_off + cw + gap
        sy = pad_t
        dr.rectangle([sx - 10, sy - 8, sx + sidebar_w - 10, H - 20], fill=PANEL, outline=GRID_LINE)
        dr.text((sx, sy), "LAYERS & PARALLAX COEFFICIENTS", font=get_font(14), fill=ACCENT)
        sy += 24
        for ly in fr["layers"]:
            dr.text(
                (sx, sy),
                f"L{ly['index']}: {ly['name'][:18]:<18}  x_coef={ly['x_coef']:.3f}  y_coef={ly['y_coef']:.3f}  flags=0x{ly['flags']:x}",
                font=get_font(11),
                fill=TEXT,
            )
            sy += 17

        sy += 12
        # Deduplicate template objects that carry sprites for thumbnail palette
        uniq_tpl = []
        seen_tpl = set()
        for it in templates:
            nm = it["object_name"]
            if nm not in seen_tpl and int(it.get("image_id", -1)) >= 0:
                seen_tpl.add(nm)
                uniq_tpl.append(it)
        dr.text((sx, sy), f"CREATE-OBJECT TEMPLATES PALETTE ({len(uniq_tpl)} unique sprites / {len(templates)} slots)", font=get_font(13), fill=ACCENT)
        sy += 24
        t_cols = 6
        t_sz = 78
        t_pad = 10
        max_rows_avail = max(1, (H - 50 - sy) // (t_sz + 24))
        max_cards = t_cols * max_rows_avail
        for i, it in enumerate(uniq_tpl[:max_cards]):
            tx = sx + (i % t_cols) * (t_sz + t_pad)
            ty = sy + (i // t_cols) * (t_sz + 24)
            dr.rectangle([tx, ty, tx + t_sz, ty + t_sz], fill=CELL, outline=GRID_LINE)
            im = bank.get(int(it["image_id"]))
            if im is not None:
                t = im.copy()
                t.thumbnail((t_sz - 6, t_sz - 6), Image.NEAREST if max(im.size) < t_sz else Image.LANCZOS)
                canvas.alpha_composite(t, (tx + (t_sz - t.width) // 2, ty + (t_sz - t.height) // 2))
            dr.text((tx, ty + t_sz + 2), it["object_name"][:13], font=get_font(9), fill=SUB)
        if len(uniq_tpl) > max_cards:
            dr.text((sx, H - 38), f"... + {len(uniq_tpl) - max_cards} more objects listed in frame_{idx:02d}_{slug}.json", font=get_font(11), fill=ACCENT)

        canvas.save(out_dir / f"layout_f{idx:02d}_{slug}.png", optimize=True)


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: pbrender.py <pbdump_output_dir>", file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    bank = BankCache(root / "images/bank")

    objects_list = json.loads((root / "data/objects.json").read_text(encoding="utf-8"))
    obj_by_name = {o["name"]: o for o in objects_list}
    sh_data = json.loads((root / "data/shaders_and_ink_effects.json").read_text(encoding="utf-8"))
    frames_data = json.loads((root / "data/frames_layouts.json").read_text(encoding="utf-8"))
    orphans_data = json.loads((root / "data/unreferenced_images.json").read_text(encoding="utf-8"))

    sh_desc_map = {}
    for e in sh_data.get("objects_with_effects", []):
        rt = e.get("runtime_actions", {})
        parts = [f"{e['ink_mode']} ({e['ink_param_hex']})"]
        if rt:
            parts.append("rt: " + ", ".join(f"{k}x{v}" for k, v in rt.items()))
        sh_desc_map[e["name"]] = " | ".join(parts)

    # Parse animations_manifest.tsv
    # obj -> {(a, d): [(iid, w, h, hx, hy, max_speed, repeat, back_to), ...]}
    anim_map: Dict[str, Dict[Tuple[int, int], List[tuple]]] = collections.OrderedDict()
    slug_map: Dict[str, str] = {}
    with open(root / "data/animations_manifest.tsv", encoding="utf-8") as fh:
        header = fh.readline()
        for line in fh:
            cols = line.rstrip("\n").split("\t")
            oname, oslug, _h, a, d, _fi, iid, w, h, hx, hy, _ax, _ay, _mn, mx, rep, bt = cols
            slug_map[oname] = oslug
            anim_map.setdefault(oname, collections.OrderedDict()).setdefault((int(a), int(d)), []).append(
                (int(iid), int(w), int(h), int(hx), int(hy), int(mx), int(rep), int(bt))
            )

    cat_items: Dict[str, List[tuple]] = collections.defaultdict(list)
    cat_anim_gifs: Dict[str, List[tuple]] = collections.defaultdict(list)
    dog_items: List[tuple] = []
    dog_gifs: List[tuple] = []

    gif_count = 0
    sheet_count = 0

    for oname, anims in anim_map.items():
        oslug = slug_map[oname]
        meta = obj_by_name.get(oname, {})
        otype = int(meta.get("type", 2))
        cat = category_of(oname, otype)
        # Generate all GIFs (including 1-frame poses) grouped by category
        for (a, d), fr in anims.items():
            frames_meta = []
            for iid, _w, _h, hx, hy, mx, _rep, _bt in fr:
                im = bank.get(iid)
                if im is not None:
                    frames_meta.append((im, hx, hy))
            if not frames_meta:
                continue
            gif_p = root / "gifs/objects" / cat / f"{oslug}_a{a}_d{d}.gif"
            if build_hotspot_gif(frames_meta, fr[0][5], gif_p):
                gif_count += 1
            if len(frames_meta) > 1:
                cat_anim_gifs[cat].append((f"{oname} a{a}d{d}", frames_meta))
                if oname in DOG_OBJECTS:
                    dog_gifs.append((f"{oname} a{a}d{d}", frames_meta))

        # Generate per-object sheet
        sheet_im = make_object_sheet(oname, sh_desc_map.get(oname, ""), anims, bank)
        sheet_p = root / "sheets/objects" / cat / f"{oslug}.png"
        sheet_p.parent.mkdir(parents=True, exist_ok=True)
        sheet_im.save(sheet_p, optimize=True)
        sheet_count += 1

        # Thumbnail for category index board
        first_iid = next(iter(anims.values()))[0][0]
        total_refs = sum(len(v) for v in anims.values())
        entry = (oname, bank.get(first_iid), f"{len(anims)} seqs | {total_refs} fr")
        cat_items[cat].append(entry)
        if oname in DOG_OBJECTS:
            dog_items.append(entry)

    # Counters (counter_frames.tsv)
    cnt_map: Dict[str, List[tuple]] = collections.OrderedDict()
    cnt_slugs: Dict[str, str] = {}
    with open(root / "data/counter_frames.tsv", encoding="utf-8") as fh:
        fh.readline()
        for line in fh:
            oname, oslug, _h, _ot, dtype, fi, iid, w, h, hx, hy = line.rstrip("\n").split("\t")
            cnt_slugs[oname] = oslug
            cnt_map.setdefault(oname, []).append((int(iid), int(w), int(h), int(hx), int(hy), dtype))

    cnt_items = []
    for oname, fr in cnt_map.items():
        oslug = cnt_slugs[oname]
        frames_meta = []
        for iid, _w, _h, hx, hy, _dt in fr:
            im = bank.get(iid)
            if im is not None:
                frames_meta.append((im, hx, hy))
        if len(frames_meta) > 1:
            build_hotspot_gif(frames_meta, 25, root / "gifs/counters" / f"{oslug}.gif")
            gif_count += 1
        elif len(frames_meta) == 1:
            build_hotspot_gif(frames_meta, 25, root / "gifs/counters" / f"{oslug}.gif")
            gif_count += 1
        # Counter sheet
        fake_anims = {(0, 0): [(x[0], x[1], x[2], x[3], x[4], 25, 0, 0) for x in fr]}
        c_sh = make_object_sheet(f"{oname} [{fr[0][5]}]", sh_desc_map.get(oname, ""), fake_anims, bank)
        cp = root / "sheets/counters" / f"{oslug}.png"
        cp.parent.mkdir(parents=True, exist_ok=True)
        c_sh.save(cp, optimize=True)
        sheet_count += 1
        cnt_items.append((oname, bank.get(fr[0][0]), f"{len(fr)} fr ({fr[0][5]})"))

    # Category Index Boards (13 clean boards covering 100% of assets)
    board_specs = [
        ("INDEX_PLAYER_AND_WEAPONS.png", "ZORBIE - PLAYER, WEAPONS & COMPANION", cat_items["player_and_weapons"]),
        ("INDEX_DOG_COMPANION.png", "ZORBIE - DOG COMPANION & FETCH FX", dog_items),
        ("INDEX_ENEMIES_AND_BOSSES.png", "ZORBIE - ENEMIES, DEMI-BOSSES & BOSSES", cat_items["enemies_and_bosses"]),
        ("INDEX_EFFECTS_FX.png", "ZORBIE - VISUAL EFFECTS (FX)", cat_items["effects_fx"]),
        ("INDEX_BACKGROUNDS.png", "ZORBIE - BACKGROUNDS & PARALLAX LAYERS", cat_items["backgrounds"]),
        ("INDEX_HUD_AND_UI.png", "ZORBIE - HUD, BUTTONS & OVERLAYS", cat_items["hud_and_ui"]),
        ("INDEX_COUNTERS.png", "ZORBIE - IMAGE-BASED COUNTERS & SCORE DIGITS", cnt_items),
        ("INDEX_SHOP_AND_ECONOMY.png", "ZORBIE - SHOP UI & UPGRADE CARDS", cat_items["shop_and_economy"]),
        ("INDEX_ITEMS_FOOD_AND_BONUS.png", "ZORBIE - ITEMS, FOOD, CHESTS & BONUS MINIGAMES", cat_items["items_food_and_bonus"]),
        ("INDEX_INTRO_CUTSCENES_CREDITS.png", "ZORBIE - INTRO, CUTSCENES, CREDITS & ENDINGS", cat_items["intro_cutscenes_credits"]),
        ("INDEX_SYSTEM_DEBUG_AND_TRASH.png", "ZORBIE - SYSTEM COLLIDERS, DEBUG & UNUSED OBJECTS", cat_items["system_debug_and_misc"]),
    ]
    for fn, title, items in board_specs:
        if items:
            make_index_board(title, f"{len(items)} objects | Full individual sprite sheets in sheets/", items, root / "sheets" / fn)

    # Orphan / Hidden Bank Images Board
    orphan_items = []
    for o in orphans_data:
        iid = o["image_id"]
        orphan_items.append((f"img_{iid:04d}", bank.get(iid), f"{o['width']}x{o['height']} h({o['hot_x']},{o['hot_y']})"))
    if orphan_items:
        make_index_board(
            "ZORBIE - UNREFERENCED / HIDDEN IMAGE BANK ENTRIES",
            f"{len(orphan_items)} orphan CH_IMAGES frames not linked in any Active animation or Counter",
            orphan_items,
            root / "sheets/INDEX_ORPHAN_HIDDEN_IMAGES.png",
        )

    # Uncrushed App Bundle UI Board
    bundle_pngs = sorted((root / "images/bundle").glob("*.png"))
    bundle_items = []
    for bp in bundle_pngs:
        im = Image.open(bp).convert("RGBA")
        bundle_items.append((bp.name, im, f"{im.width}x{im.height}"))
    if bundle_items:
        make_index_board(
            "ZORBIE - UNCRUSHED iOS APP BUNDLE UI & ICONS",
            f"{len(bundle_items)} standard RGBA PNGs uncrushed from Apple CgBI / app root",
            bundle_items,
            root / "sheets/INDEX_APP_BUNDLE_UI.png",
            cols=8,
            thumb=170,
        )

    # 10 Animated Category Showcase GIFs
    showcase_specs = [
        ("showcase_01_player_and_weapons.gif", "ZORBIE - PLAYER & WEAPONS", cat_anim_gifs["player_and_weapons"]),
        ("showcase_02_dog_companion.gif", "ZORBIE - DOG COMPANION & FX", dog_gifs),
        ("showcase_03_enemies_and_bosses.gif", "ZORBIE - ENEMIES & BOSSES", cat_anim_gifs["enemies_and_bosses"]),
        ("showcase_04_effects_fx.gif", "ZORBIE - VISUAL EFFECTS (FX)", cat_anim_gifs["effects_fx"]),
        ("showcase_05_backgrounds.gif", "ZORBIE - ANIMATED BACKGROUNDS", cat_anim_gifs["backgrounds"]),
        ("showcase_06_hud_and_ui.gif", "ZORBIE - HUD & UI", cat_anim_gifs["hud_and_ui"]),
        ("showcase_07_shop_and_economy.gif", "ZORBIE - SHOP UI", cat_anim_gifs["shop_and_economy"]),
        ("showcase_08_items_food_and_bonus.gif", "ZORBIE - ITEMS, FOOD & BONUS", cat_anim_gifs["items_food_and_bonus"]),
        ("showcase_09_intro_cutscenes_credits.gif", "ZORBIE - INTRO, CUTSCENES & CREDITS", cat_anim_gifs["intro_cutscenes_credits"]),
        ("showcase_10_system_debug_and_misc.gif", "ZORBIE - SYSTEM & MISC", cat_anim_gifs["system_debug_and_misc"]),
    ]
    showcase_count = 0
    for fn, title, lst in showcase_specs:
        if lst and make_showcase_gif(title, lst, root / "gifs/showcases" / fn):
            showcase_count += 1

    render_shader_board(root, sh_data, obj_by_name, bank)
    render_layouts(root, frames_data, bank)

    print(
        f"pbrender complete: {gif_count} GIFs, {sheet_count} sheets, "
        f"{showcase_count} showcases, {len(frames_data)} visual layouts"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
