#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把雪翼全拼码表编译成自研引擎的拼音词库（snowpinyin.lex, magic SWP1）。

与五笔 .lex 的区别：拼音编码是变长 a-z 串，无法压进五笔那套
(len<<20 | 4*5bit) 的 32 位键，所以这里用「按 code 字节串排序 +
二分 + 前缀范围扫描」的独立索引。

格式（小端，全文件一次性读入内存）：
    Header   40B  magic "SWP1", version, entryCount, candCount,
                  poolSize, indexOff, candOff, poolOff, codeSize, codeOff
    Entry    16B  codeOff(u32) codeLen(u16) flags(u16) first(u32) count(u32)
                  按 code 的 ASCII 字节序升序；flags bit0=简拼条目
    Cand     12B  textOff(u32) textLen(u16) flags(u16) weight(u32)
    TextPool      UTF-16LE 连续字符串，无 NUL
    CodePool      ASCII 小写拼音串（无空格），无 NUL

每个词建两类索引：
  * 全拼：音节去掉空格连写，如 "xue yi wu bi" -> "xueyiwubi"
  * 简拼：各音节首字母，如 "xue yi wu bi" -> "xywb"（仅对多音节且
    权重 >= ABBR_MIN_WEIGHT 的词生成，避免索引膨胀）

用法：
  python tools/build_pinyin_table.py \
      --out D:\\SnowWubi\\IME\\assets\\snowpinyin.lex
"""
from __future__ import annotations

import argparse
import json
import random
import re
import struct
from collections import defaultdict
from pathlib import Path

MAGIC = b"SWP1"
VERSION = 1
ROOT = Path(__file__).resolve().parent.parent           # IME
SNOWROOT = ROOT.parent / "Source" / "snowwubi"          # Source/snowwubi
DEFAULT_SOURCES = [
    SNOWROOT / "rime" / "vendor" / "snowpinyin_base.dict.yaml",
    SNOWROOT / "rime" / "dicts" / "snowpinyin_user.dict.yaml",
]
SYL_RE = re.compile(r"^[a-z]+$")
ABBR_MIN_WEIGHT = 12        # 只给较高频的多音节词建简拼
MAX_TEXT_LEN = 24


def iter_entries(path: Path):
    started = False
    with path.open("r", encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.rstrip("\r\n")
            if not started:
                if line.strip() == "...":
                    started = True
                continue
            if not line or line.lstrip().startswith("#") or line.lstrip().startswith("##"):
                continue
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            text, code = parts[0].strip(), parts[1].strip().lower()
            weight = 0
            if len(parts) >= 3:
                try:
                    weight = int(float(parts[2]))
                except ValueError:
                    weight = 0
            yield text, code, weight


def build(sources: list[Path]) -> tuple[dict[str, dict[str, int]], dict]:
    """code -> {text: weight}"""
    table: dict[str, dict[str, int]] = defaultdict(dict)
    stats = {"lines": 0, "kept": 0, "bad_syllable": 0, "bad_text": 0,
             "full": 0, "abbr": 0, "per_file": {}}

    def put(code: str, text: str, weight: int) -> None:
        old = table[code].get(text)
        if old is None or weight > old:
            table[code][text] = weight

    for src in sources:
        if not src.exists():
            print(f"  [跳过] 不存在: {src}")
            continue
        n = 0
        for text, code, weight in iter_entries(src):
            stats["lines"] += 1
            syls = code.split()
            if not text or len(text) > MAX_TEXT_LEN or any(ord(ch) > 0xFFFF for ch in text):
                stats["bad_text"] += 1
                continue
            if not syls or any(not SYL_RE.match(s) for s in syls):
                stats["bad_syllable"] += 1
                continue
            w = weight if weight > 0 else 50
            full = "".join(syls)
            put(full, text, w)
            stats["full"] += 1
            if len(syls) >= 2 and w >= ABBR_MIN_WEIGHT:
                abbr = "".join(s[0] for s in syls)
                # 简拼权重略低于全拼，避免简拼候选压过精确全拼
                put(abbr, text, max(1, w * 3 // 4))
                stats["abbr"] += 1
            n += 1
            stats["kept"] += 1
        stats["per_file"][src.name] = n
    return table, stats


def serialize(table: dict[str, dict[str, int]]) -> tuple[bytes, dict]:
    codes = sorted(table.keys())
    text_pool = bytearray()
    text_map: dict[str, tuple[int, int]] = {}
    cands: list[tuple[int, int, int, int]] = []
    entries: list[tuple[int, int, int, int, int]] = []   # codeOff,len,flags,first,count
    code_pool = bytearray()

    for code in codes:
        items = sorted(table[code].items(), key=lambda kv: (-kv[1], kv[0]))
        code_off = len(code_pool)
        cb = code.encode("ascii")
        code_pool += cb
        first = len(cands)
        for text, weight in items:
            if text not in text_map:
                off = len(text_pool)
                enc = text.encode("utf-16-le")
                text_pool += enc
                text_map[text] = (off, len(enc) // 2)
            off, tlen = text_map[text]
            cands.append((off, tlen, 0, weight))
        # 简拼条目标记：code 全为首字母且该 code 在全拼表里不存在时无法判定，
        # 这里用「是否同时存在以该 code 为前音节开头的更长全拼」不可靠，
        # 改为生成阶段直接不写 flags（C++ 侧不依赖它），flags 恒 0。
        entries.append((code_off, len(cb), 0, first, len(items)))

    index_off = 40
    cand_off = index_off + 16 * len(entries)
    pool_off = cand_off + 12 * len(cands)
    code_off = pool_off + len(text_pool)

    out = bytearray()
    out += MAGIC
    out += struct.pack("<9I", VERSION, len(entries), len(cands), len(text_pool),
                       index_off, cand_off, pool_off, len(code_pool), code_off)
    for co, cl, fl, first, count in entries:
        out += struct.pack("<IHHII", co, cl, fl, first, count)
    for to, tl, fl, w in cands:
        out += struct.pack("<IHHI", to, tl, fl, w)
    out += text_pool
    out += code_pool
    meta = {"codes": len(entries), "candidates": len(cands),
            "textBytes": len(text_pool), "codeBytes": len(code_pool),
            "bytes": len(out)}
    return bytes(out), meta


def self_check(blob: bytes, table: dict[str, dict[str, int]], samples: int = 300) -> list[str]:
    problems: list[str] = []
    if blob[:4] != MAGIC:
        return ["magic 不对"]
    ver, nentry, ncand, poolsize, ioff, coff, poff, csize, cpoff = struct.unpack_from("<9I", blob, 4)
    if len(blob) != cpoff + csize:
        problems.append(f"长度不符: {len(blob)} != {cpoff}+{csize}")
    if poff + poolsize != cpoff:
        problems.append("TextPool 与 CodePool 不连续")

    def read_code(i: int) -> str:
        co, cl, fl, first, count = struct.unpack_from("<IHHII", blob, ioff + 16 * i)
        return blob[cpoff + co: cpoff + co + cl].decode("ascii")

    def lookup(code: str) -> list[str]:
        lo, hi = 0, nentry - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            c = read_code(mid)
            if c == code:
                co, cl, fl, first, count = struct.unpack_from("<IHHII", blob, ioff + 16 * mid)
                out = []
                for k in range(count):
                    to, tl, fl2, w = struct.unpack_from("<IHHI", blob, coff + 12 * (first + k))
                    out.append(blob[poff + to: poff + to + 2 * tl].decode("utf-16-le"))
                return out
            if c < code:
                lo = mid + 1
            else:
                hi = mid - 1
        return []

    random.seed(11)
    for code in random.sample(sorted(table.keys()), min(samples, len(table))):
        expect = [t for t, _ in sorted(table[code].items(), key=lambda kv: (-kv[1], kv[0]))]
        got = lookup(code)
        if got != expect:
            problems.append(f"{code} 候选不一致: {got[:3]} vs {expect[:3]}")
    for code in ("ni", "xueyiwubi", "xywb", "zhongguo", "a", "z"):
        got = lookup(code)
        print(f"  取样 {code}: {got[:6]}")
    return problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "assets" / "snowpinyin.lex"))
    ap.add_argument("--report", default="")
    a = ap.parse_args()

    print("源码表:")
    for s in DEFAULT_SOURCES:
        print(f"  - {s}  存在={s.exists()}")
    table, stats = build(DEFAULT_SOURCES)
    blob, meta = serialize(table)

    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(blob)

    problems = self_check(blob, table)
    print("\n统计:")
    print(f"  读入行 {stats['lines']}  收录 {stats['kept']}  "
          f"全拼索引 {stats['full']}  简拼索引 {stats['abbr']}")
    print(f"  非法音节 {stats['bad_syllable']}  非法文本 {stats['bad_text']}")
    for k, v in stats["per_file"].items():
        print(f"    {k}: {v}")
    print("\n产物:")
    print(f"  {out}  {meta['bytes']/1048576:.2f} MB")
    print(f"  码条 {meta['codes']}  候选 {meta['candidates']}  "
          f"文本池 {meta['textBytes']/1024:.0f} KB  编码池 {meta['codeBytes']/1024:.0f} KB")
    print(f"\n自检: {'通过' if not problems else '失败'}")
    for p in problems[:10]:
        print("  !", p)
    if a.report:
        Path(a.report).write_text(json.dumps(
            {"stats": stats, "meta": meta, "problems": problems},
            ensure_ascii=False, indent=2), encoding="utf-8")
    return 0 if not problems else 1


if __name__ == "__main__":
    raise SystemExit(main())
