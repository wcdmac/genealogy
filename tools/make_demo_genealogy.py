#!/usr/bin/env python3
"""生成“云氏示范宗谱”全功能演示库。

数据为虚构合成谱例，人物、地名、事件均不对应真实家族或史实，
目的只是让 genealogy 的每一项家谱功能都有可操作的展示样本。

用法：
  python3 tools/make_demo_genealogy.py

产物默认写入 examples/demo/：
  yun-demo.db          全功能主谱
  yun-demo-validation.db 校验规则反例库
  attachments-src/     可复现的肖像/扫描件源文件
  out/                 谱书、世系图、古籍版式、GEDCOM、备份、校验报告
  功能演示矩阵.md       设计文档功能项 ↔ 数据/命令对照
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

ROOT = Path(__file__).resolve().parent.parent
DEMO = ROOT / "examples" / "demo"
OUT = DEMO / "out"
SRC = DEMO / "attachments-src"
MAIN_DB = DEMO / "yun-demo.db"
VALID_DB = DEMO / "yun-demo-validation.db"

DEFAULT_LINEAGE_ID = "0" * 26
BOOK_SUBJECT = "book"

ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def ulid(counter: int) -> str:
  ms = int(time.time() * 1000) & ((1 << 48) - 1)
  n = (ms << 80) | (counter & ((1 << 80) - 1))
  s = ""
  for i in range(25, -1, -1):
    s += ALPHABET[(n >> (i * 5)) & 31]
  return s


def png_chunk(kind: bytes, data: bytes) -> bytes:
  return (struct.pack(">I", len(data)) + kind + data +
          struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))


def write_png(path: Path, width: int, height: int,
              paint, seed: int) -> None:
  """无第三方依赖生成示例 PNG；paint(x,y,seed)->(r,g,b)。"""
  rows = bytearray()
  for y in range(height):
    rows.append(0)  # filter type 0
    for x in range(width):
      rows.extend(paint(x, y, seed))
  ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
  path.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", ihdr) +
                   png_chunk(b"IDAT", zlib.compress(bytes(rows), 9)) +
                   png_chunk(b"IEND", b""))


def portrait_paint(x: int, y: int, seed: int) -> Tuple[int, int, int]:
  # 仿古绢本底 + 几何化人像剪影；仅作附件功能示例，非真实肖像。
  base = (218 - y // 5, 205 - y // 6, 178 - y // 7)
  cx, cy = 80, 72
  if (x - cx) ** 2 + (y - cy) ** 2 < 30 ** 2:
    return (96 + seed % 20, 78, 60)
  if 108 < y < 196 and abs(x - 80) < 52 - (y - 108) // 4:
    return (72 + seed % 16, 58, 48)
  if y > 190:
    return (150, 132, 104)
  return base


def scan_paint(x: int, y: int, seed: int) -> Tuple[int, int, int]:
  ink = 42 if (y % 18 in (2, 3, 4) and 12 < x < 148 and x % 7 != 0) else 244
  return (ink, ink - 2, ink - 8)


def photo_paint(x: int, y: int, seed: int) -> Tuple[int, int, int]:
  band = int(y / 16) % 2
  return (92 + band * 30 + seed % 9, 126 + band * 18, 158 + band * 12)


def other_paint(x: int, y: int, seed: int) -> Tuple[int, int, int]:
  return (48 + (x * y // 97) % 60, 64 + (x + y) % 40, 88 + seed % 24)


class Genea:
  def __init__(self, db: Path, cli: Path):
    self.db = str(db)
    self.cli = str(cli)

  def run(self, args: Sequence[str], check: bool = True,
          fmt: Optional[str] = "json") -> subprocess.CompletedProcess:
    cmd = [self.cli, "--db", self.db]
    if fmt:
      cmd += ["--format", fmt]
    cmd += list(args)
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                       errors="replace")
    if check and p.returncode != 0:
      raise RuntimeError(f"genea 失败: {' '.join(args)}\nrc={p.returncode}\n"
                         f"stdout={p.stdout[:1200]}\nstderr={p.stderr[:1200]}")
    return p

  def json(self, args: Sequence[str]) -> Any:
    p = self.run(args)
    text = p.stdout.strip()
    return json.loads(text) if text else None

  def text(self, args: Sequence[str], check: bool = True) -> str:
    return self.run(args, check=check, fmt=None).stdout

  def batch(self, commands: List[List[str]], actor: Optional[str] = None,
            reason: Optional[str] = None, stop_on_error: bool = True) -> List[dict]:
    cmd = [self.cli, "--db", self.db, "--format", "json"]
    if actor:
      cmd += ["--actor", actor]
    if reason:
      cmd += ["--reason", reason]
    cmd += ["--input", "-"]
    if stop_on_error:
      cmd += ["--stop-on-error"]
    p = subprocess.run(cmd, input=json.dumps(commands, ensure_ascii=False),
                       capture_output=True, text=True, encoding="utf-8",
                       errors="replace")
    if p.returncode != 0:
      raise RuntimeError(f"批处理失败: rc={p.returncode}\n{p.stdout[:2000]}\n"
                         f"{p.stderr[:1200]}")
    rows = json.loads(p.stdout)
    for row in rows:
      if row.get("exit_code", 0) != 0:
        raise RuntimeError(f"批处理器失败: {row.get('argv')}\n{row}")
    return rows


def cli_path() -> Path:
  override = os.environ.get("GENEA_BIN")
  if override:
    return Path(override)
  for name in ("genea.exe", "genea"):
    p = ROOT / "build" / "bin" / name
    if p.exists():
      return p
  raise SystemExit("找不到 genea 可执行文件；请先构建，或设置 GENEA_BIN")


CLI = cli_path()


def prepare_dirs() -> None:
  DEMO.mkdir(parents=True, exist_ok=True)
  OUT.mkdir(parents=True, exist_ok=True)
  SRC.mkdir(parents=True, exist_ok=True)
  for db in (MAIN_DB, VALID_DB):
    for suffix in ("", "-wal", "-shm"):
      p = Path(str(db) + suffix)
      if p.exists():
        p.unlink()
  attach_dir = DEMO / "attachments"
  if attach_dir.exists():
    shutil.rmtree(attach_dir)


def jdump(obj: Any) -> str:
  return json.dumps(obj, ensure_ascii=False)


# 少量老谱原文刻意保留，用来演示 R12「原文保留但未能换算」与历法工具；
# 其余年月日统一折成 ISO，避免主谱被 40 余条 R12 信息噪声淹没。
KEEP_RAW_DATES = {
  "道光二年四月初八", "光绪六年十一月十二日", "同治三年四月初四",
}
ERA_BASE = {"道光": 1821, "咸丰": 1851, "同治": 1862, "光绪": 1875,
            "宣统": 1909, "民国": 1911}
CN_DIGITS = {"一": 1, "二": 2, "三": 3, "四": 4, "五": 5, "六": 6,
             "七": 7, "八": 8, "九": 9}
CN_MONTH = {"正": 1, "一": 1, "二": 2, "三": 3, "四": 4, "五": 5,
            "六": 6, "七": 7, "八": 8, "九": 9, "十": 10,
            "十一": 11, "十二": 12}


def cn_year(text: str) -> Optional[int]:
  if text == "十":
    return 10
  if "十" in text:
    a, b = text.split("十", 1)
    tens = CN_DIGITS.get(a, 1) if a else 1
    ones = CN_DIGITS.get(b, 0) if b else 0
    return tens * 10 + ones
  return CN_DIGITS.get(text)


def normalize_date(text: Optional[str]) -> Optional[str]:
  if not text or text in KEEP_RAW_DATES:
    return text
  m = re.match(r"^(道光|咸丰|同治|光绪|宣统|民国)([一二三四五六七八九十]+)年(.*)$", text)
  if not m:
    return text
  year = cn_year(m.group(2))
  if year is None:
    return text
  iso_year = ERA_BASE[m.group(1)] + year
  rest = m.group(3).strip()
  if not rest:
    return f"{iso_year:04d}"
  mm = re.match(r"^(十一|十二|正|[一二三四五六七八九十])月$", rest)
  if mm:
    return f"{iso_year:04d}-{CN_MONTH[mm.group(1)]:02d}"
  return text


def add_person(g: Genea, spec: dict, ids: Dict[str, str],
               revs: Dict[str, int]) -> None:
  args = ["person", "add", "--family-name", spec["family"],
          "--given-name", spec["given"], "--gender", spec["gender"]]
  if spec.get("birth"):
    args += ["--birth", normalize_date(spec["birth"])]
  if spec.get("death"):
    args += ["--death", normalize_date(spec["death"])]
  if spec.get("branch"):
    args += ["--branch", ids["branch_" + spec["branch"]]]
  if spec.get("generation") is not None:
    args += ["--generation", str(spec["generation"])]
  if spec.get("order") is not None:
    args += ["--birth-order", str(spec["order"])]
  if spec.get("father"):
    args += ["--father", ids[spec["father"]]]
  if spec.get("mother"):
    args += ["--mother", ids[spec["mother"]]]
  if spec.get("courtesy"):
    args += ["--courtesy-name", spec["courtesy"]]
  if spec.get("biography"):
    args += ["--biography", spec["biography"]]
  if spec.get("living"):
    args += ["--living"]
  made = g.json(args)
  key = spec["key"]
  ids[key] = made["id"]
  revs[key] = made.get("rev", 1)

  patch: Dict[str, Any] = {}
  for field in ("art_name", "posthumous_title", "alias", "privacy_level",
                "is_heir", "note"):
    if field in spec:
      patch[field] = spec[field]
  for field, ref in (("birth_place_id", "birth_place"),
                     ("death_place_id", "death_place"),
                     ("burial_place_id", "burial_place")):
    if ref in spec:
      patch[field] = ids[spec[ref]]
  if patch:
    patch["rev"] = revs[key]
    updated = g.json(["person", "update", ids[key], "--json", jdump(patch)])
    revs[key] = updated.get("rev", revs[key] + 1)


def P(key: str, given: str, gender: str = "male", generation: Optional[int] = None,
      father: Optional[str] = None, mother: Optional[str] = None,
      branch: Optional[str] = None, birth: Optional[str] = None,
      death: Optional[str] = None, order: Optional[int] = None,
      courtesy: Optional[str] = None, art: Optional[str] = None,
      posthumous: Optional[str] = None, alias: Optional[str] = None,
      privacy: str = "kin", living: bool = False, heir: bool = False,
      bio: Optional[str] = None, note: Optional[str] = None,
      birth_place: Optional[str] = None, death_place: Optional[str] = None,
      burial_place: Optional[str] = None) -> dict:
  d: Dict[str, Any] = {
    "key": key, "family": "云", "given": given, "gender": gender,
    "generation": generation, "father": father, "mother": mother,
    "branch": branch, "birth": birth, "death": death, "order": order,
    "courtesy": courtesy, "privacy_level": privacy, "living": living,
    "biography": bio,
  }
  if art:
    d["art_name"] = art
  if posthumous:
    d["posthumous_title"] = posthumous
  if alias:
    d["alias"] = alias
  if heir:
    d["is_heir"] = True
  if note:
    d["note"] = note
  if birth_place:
    d["birth_place"] = birth_place
  if death_place:
    d["death_place"] = death_place
  if burial_place:
    d["burial_place"] = burial_place
  return d


def spouse(key: str, family: str, given: str, gender: str,
           birth: Optional[str] = None, death: Optional[str] = None,
           bio: Optional[str] = None, note: Optional[str] = None,
           privacy: str = "kin", living: bool = False,
           birth_place: Optional[str] = None) -> dict:
  d = P(key, given, gender=gender, birth=birth, death=death, bio=bio,
        privacy=privacy, living=living, birth_place=birth_place)
  d["family"] = family
  return d


PERSONS: List[dict] = [
  # 第 1 世：谱级派语“天”字
  P("ancestor", "天禄", generation=1, birth="道光二年四月初八",
    death="光绪六年十一月十二日", courtesy="锡卿", art="拙庵",
    posthumous="文安", alias="云大", privacy="public", heir=True,
    bio="始祖。由石桥镇迁云家坳，置田筑室，立求真堂。",
    note="示范谱起点；生卒皆照录老谱原文。",
    birth_place="town", death_place="village", burial_place="grave"),
  spouse("ancestor_wife", "陈", "婉卿", "female", "道光四年", "光绪九年",
         bio="始祖元配，抚三子一女，主持家祭。", birth_place="county"),

  # 第 2 世：三房分派，各房派语首字
  P("b1", "守拙", generation=2, father="ancestor", mother="ancestor_wife",
    branch="b1", birth="道光二十六年三月", death="宣统二年", order=1,
    courtesy="子强", art="守拙老人", privacy="public", heir=True,
    bio="长房始迁祖。娶李氏，续周氏、王氏，子孙最盛。",
    birth_place="village", burial_place="grave"),
  P("b2", "承训", generation=2, father="ancestor", mother="ancestor_wife",
    branch="b2", birth="道光二十九年", death="民国三年", order=2,
    courtesy="希孟", art="补读书屋", privacy="public",
    bio="二房祖。以岁贡生授徒乡里，立家训十二条。",
    birth_place="village", burial_place="grave"),
  P("b3", "怀清", generation=2, father="ancestor", mother="ancestor_wife",
    branch="b3", birth="咸丰二年", death="民国八年", order=3,
    courtesy="湛如", art="清溪", privacy="public",
    bio="三房祖。精医术，开药铺于石桥镇。",
    birth_place="village", burial_place="grave"),
  P("b4", "承婉", "female", generation=2, father="ancestor",
    mother="ancestor_wife", birth="咸丰五年", death="民国十年", order=4,
    bio="长女，适林氏。外亲一支附见谱末。", privacy="kin",
    birth_place="village", burial_place="grave"),

  # 第 2 世配偶
  spouse("b1_w1", "李", "婉贞", "female", "道光二十八年", "光绪十八年",
         bio="长房元配。", birth_place="county"),
  spouse("b1_c1", "周", "妙音", "female", "咸丰三年", "光绪三十一年",
         bio="长房侧室，善纺织。", note="侧室，例得附书。"),
  spouse("b1_w2", "王", "素云", "female", "咸丰六年", "民国十五年",
         bio="长房继室，主持重修族谱。"),
  spouse("b2_w1", "赵", "宜人", "female", "咸丰元年", "光绪三十三年",
         bio="二房元配。"),
  spouse("b2_w2", "孙", "佩兰", "female", "咸丰九年", "民国十九年",
         bio="二房继室。"),
  spouse("b3_w1", "冯", "静姝", "female", "咸丰四年", "民国十二年",
         bio="三房元配。"),
  spouse("b4_h", "林", "启泰", "male", "咸丰三年", "民国十四年",
         bio="承婉之夫，外亲。"),

  # 第 3 世
  P("c1", "正纲", generation=3, father="b1", mother="b1_w1", branch="b1",
    birth="同治三年四月初四", death="民国二十一年", order=1,
    courtesy="振之", art="存诚", privacy="public", heir=True,
    bio="长房长孙，光绪年间补廪膳生。",
    birth_place="village", burial_place="grave"),
  P("c2", "正纪", generation=3, father="b1", mother="b1_w1", branch="b1",
    birth="同治六年", death="民国二十四年", order=3,
    note="行二早殇未录，故行几自一跳三。", bio="长房次子。"),
  P("c3", "正衡", generation=3, father="b1", mother="b1_c1", branch="b1",
    birth="同治八年", death="民国十八年", order=1,
    bio="侧室所出，长房分支。"),
  P("dup1", "承业", generation=3, father="b1", mother="b1_w1", branch="b1",
    birth="光绪六年", order=4,
    note="与三房云承业同名同年，待 merge inspect 人工裁定。"),
  P("dup2", "承业", generation=3, father="b3", mother="b3_w1", branch="b3",
    birth="光绪六年", order=2,
    note="与长房云承业同名同年，不可直接合并。"),
  P("c5", "先觉", generation=3, father="b2", mother="b2_w1", branch="b2",
    birth="光绪二年", death="民国二十六年", order=1, courtesy="先之",
    bio="二房长子，创办族学。", birth_place="village", burial_place="grave"),
  P("c6", "先敏", "female", generation=3, father="b2", mother="b2_w1",
    birth="光绪五年", death="民国三十年", order=2,
    bio="二房长女，适钱氏。"),
  P("c7", "先达", generation=3, father="b2", mother="b2_w2", branch="b2",
    birth="光绪九年", death="民国三十一年", order=1,
    bio="二房继室所出。"),
  P("c8", "清远", generation=3, father="b3", mother="b3_w1", branch="b3",
    birth="光绪三年", death="民国二十七年", order=1,
    courtesy="澹庵", bio="三房长子，承父业行医。",
    birth_place="village", burial_place="grave"),
  P("c9", "清蕙", "female", generation=3, father="b3", mother="b3_w1",
    birth="光绪七年", death="民国三十三年", order=2,
    bio="三房次女，适傅氏。"),
  spouse("c1_w", "沈", "玉书", "female", "同治五年", "民国二十二年"),
  spouse("c2_w", "许", "氏", "female", "同治九年", "民国二十五年"),
  spouse("c3_w", "罗", "清芬", "female", "光绪元年", "民国二十九年"),
  spouse("c5_w", "钱", "瑞芝", "female", "光绪四年", "民国三十二年"),
  spouse("c7_w", "苏", "婉仪", "female", "光绪十一年", "民国三十五年"),
  spouse("c8_w", "何", "淑贞", "female", "光绪五年", "民国三十六年"),

  # 第 4 世
  P("d1", "传经", generation=4, father="c1", mother="c1_w", branch="b1",
    birth="光绪二十一年", death="1975-11-03", order=1,
    courtesy="纬卿", art="一经", privacy="public",
    bio="长房四世。民国间迁徙省城，后返里。",
    birth_place="village", death_place="county", burial_place="grave"),
  P("d2", "传纬", generation=4, father="c2", mother="c2_w", branch="b1",
    birth="光绪二十四年", death="1978-02-11", order=1,
    alias="传经次子", note="出嗣叔父云正纪；生父为云正纲。",
    bio="出嗣长房二支。"),
  P("d3", "传薪", generation=4, father="c3", mother="c3_w", branch="b1",
    birth="光绪二十七年", death="1981-06-12", order=1,
    bio="侧室一支。"),
  P("d4", "启泰", generation=4, father="c5", mother="c5_w", branch="b2",
    birth="光绪二十三年", death="1972-09-08", order=1,
    bio="二房四世，族学主教。", birth_place="village", burial_place="grave"),
  P("d5", "启安", generation=4, father="c5", mother="c5_w", branch="b2",
    birth="光绪二十八年", death="1983-04-05", order=2,
    bio="二房次子。"),
  P("d6", "启元", generation=4, father="c7", mother="c7_w", branch="b2",
    birth="民国元年", death="1988-12-19", order=1,
    bio="二房继室一支。"),
  P("d7", "履端", generation=4, father="c8", mother="c8_w", branch="b3",
    birth="光绪二十五年", death="1976-08-21", order=1,
    bio="三房四世，承医业。", birth_place="village", burial_place="grave"),
  P("d8", "履祥", generation=4, father="c8", mother="c8_w", branch="b3",
    birth="光绪三十一年", death="1990-03-14", order=2,
    bio="三房次子。"),
  spouse("d1_w", "梁", "蕴玉", "female", "民国二年", "1998-04-12"),
  spouse("d3_w", "叶", "知秋", "female", "民国五年", "2001-10-03"),
  spouse("d4_w", "范", "佩玉", "female", "民国四年", "1994-07-22"),
  spouse("d6_w", "石", "静宜", "female", "民国九年", "2003-01-19"),
  spouse("d7_w", "柳", "如眉", "female", "民国六年", "1999-11-08"),

  # 第 5 世
  P("e1", "家麟", generation=5, father="d1", mother="d1_w", branch="b1",
    birth="1927-04-18", death="2014-12-02", order=1, courtesy="瑞生",
    art="石桥散人", privacy="public", heir=True,
    bio="长房五世，退休后主修第四次谱。",
    birth_place="county", death_place="county", burial_place="grave"),
  P("e2", "家瑞", "female", generation=5, father="d1", mother="d1_w",
    birth="1930-08-09", death="2019-05-16", order=2,
    bio="长房长女，适唐氏。"),
  P("e3", "家骏", generation=5, father="d1", mother="d1_w", branch="b1",
    birth="1933-02-14", death="2020-09-30", order=3,
    privacy="private", bio="在世时拒绝公开生卒细节；谱中仅留名。",
    note="隐私样本：private。", birth_place="county"),
  P("e4", "家桢", generation=5, father="d3", mother="d3_w", branch="b1",
    birth="1935-06-07", death="2018-03-11", order=1,
    bio="侧室一支五世。"),
  P("e5", "后昌", generation=5, father="d4", mother="d4_w", branch="b2",
    birth="1931-09-21", death="2016-07-04", order=1,
    bio="二房五世，族谱数字化发起人。", birth_place="village",
    burial_place="grave"),
  P("e6", "后祺", generation=5, father="d4", mother="d4_w", branch="b2",
    birth="1938-12-05", death="2021-02-17", order=2,
    bio="二房次子。"),
  P("e7", "信恒", generation=5, father="d6", mother="d6_w", branch="b2",
    birth="1941-03-16", death="2022-10-11", order=1,
    bio="二房继室一支五世。"),
  P("e8", "信芳", "female", generation=5, father="d7", mother="d7_w",
    birth="1944-07-23", death="2023-01-06", order=1,
    bio="三房长女。"),
  P("e9", "信邦", generation=5, father="d7", mother="d7_w", branch="b3",
    birth="1947-11-09", death="2024-05-28", order=2,
    bio="三房五世，迁徙记录主体。", birth_place="village"),
  spouse("e1_w", "唐", "婉玲", "female", "1932-05-14", "2025-01-09",
         bio="家麟之妻。"),
  spouse("e4_w", "白", "慕兰", "female", "1939-10-02", "2022-08-30"),
  spouse("e5_w", "顾", "清岚", "female", "1936-02-25", "2020-11-14"),
  spouse("e7_w", "梅", "知雪", "female", "1945-09-17", "2023-06-02"),
  spouse("e9_w", "江", "月明", "female", "1950-04-11"),

  # 第 6 世
  P("f1", "诗涵", generation=6, father="e1", mother="e1_w", branch="b1",
    birth="1955-03-22", order=1, courtesy="涵之", privacy="public",
    living=True, bio="长房六世，现居省城，谱书电子版提供者。",
    birth_place="county", note="公开样本：public，在世。"),
  P("f2", "诗蕴", "female", generation=6, father="e1", mother="e1_w",
    birth="1958-09-14", order=2, privacy="kin", living=True,
    bio="长房次女。"),
  P("f3", "仁远", generation=6, father="e4", mother="e4_w", branch="b1",
    birth="1962-01-08", order=1, privacy="kin", living=True,
    bio="侧室一支六世。"),
  P("f4", "仁厚", generation=6, father="e5", mother="e5_w", branch="b2",
    birth="1960-07-19", order=1, privacy="kin", living=True,
    bio="二房六世。"),
  P("f5", "勤修", generation=6, father="e7", mother="e7_w", branch="b2",
    birth="1968-11-30", order=1, privacy="kin", living=True,
    bio="二房六世，负责祠堂修缮。"),
  P("f6", "勤学", "female", generation=6, father="e9", mother="e9_w",
    branch="b3", birth="1972-05-06", order=1, privacy="kin", living=True,
    bio="三房六世，招林志远入赘，子女从母姓。"),
  P("f7", "勤俭", "female", generation=6, father="e9", mother="e9_w",
    birth="1975-12-18", order=2, privacy="private", living=True,
    bio="三房次女，隐私脱敏样本。", note="隐私样本：private。"),
  spouse("f1_w", "何", "思远", "female", "1957-08-03", privacy="kin",
         living=True),
  spouse("f3_w", "陆", "智敏", "female", "1965-04-12", privacy="kin",
         living=True),
  spouse("f4_w", "程", "文英", "female", "1963-10-21", privacy="kin",
         living=True),
  spouse("f5_w", "韩", "梅", "female", "1970-02-28", privacy="kin",
         living=True),
  spouse("f6_h", "林", "志远", "male", "1970-09-15", privacy="kin",
         living=True, note="入赘云氏，子女从母姓。"),

  # 第 7 世
  P("g1", "书言", generation=7, father="f1", mother="f1_w", branch="b1",
    birth="1981-06-11", order=1, privacy="public", living=True,
    bio="长房七世，本谱数字化校订者。", birth_place="county"),
  P("g2", "书雅", "female", generation=7, father="f1", mother="f1_w",
    birth="1985-02-27", order=2, privacy="kin", living=True),
  P("g3", "厚德", generation=7, father="f3", mother="f3_w", branch="b1",
    birth="1990-09-05", order=1, privacy="kin", living=True,
    bio="侧室一支七世。"),
  P("g4", "厚生", generation=7, father="f4", mother="f4_w", branch="b2",
    birth="1988-04-16", order=1, privacy="kin", living=True),
  P("g5", "俭让", generation=7, father="f5", mother="f5_w", branch="b2",
    birth="1995-12-01", order=1, privacy="kin", living=True),
  P("g6", "俭恭", generation=7, father="f6_h", mother="f6", branch="b3",
    birth="1998-08-19", order=1, privacy="kin", living=True,
    note="入赘婚姻所出，从母姓。"),
  P("g7", "俭勤", "female", generation=7, father="f6_h", mother="f6",
    birth="2001-03-30", order=2, privacy="private", living=True),
  spouse("g1_w", "许", "清欢", "female", "1983-11-22", privacy="kin",
         living=True),
  spouse("g3_w", "宋", "佳宁", "female", "1992-07-08", privacy="kin",
         living=True),
  spouse("g6_w", "赵", "梓涵", "female", "1999-01-25", privacy="kin",
         living=True),

  # 第 8 世
  P("h1", "继祖", generation=8, father="g1", mother="g1_w", branch="b1",
    birth="2012-05-14", order=1, privacy="kin", living=True,
    bio="长房八世， youngest sample。"),
  P("h2", "立诚", generation=8, father="g3", mother="g3_w", branch="b1",
    birth="2018-10-07", order=1, privacy="kin", living=True),
  P("h3", "兴让", generation=8, father="g6", mother="g6_w", branch="b3",
    birth="2023-06-18", order=1, privacy="private", living=True,
    bio="三房八世；private 样本，导出分发时脱敏。"),
]

NAME_VARIANTS = [
  ("ancestor", "天禄", "genealogy", "谱名", True),
  ("ancestor", "阿禄", "infant", "乳名"),
  ("ancestor", "锡卿", "school", "学名"),
  ("ancestor", "云大", "renamed", "早年改名"),
  ("ancestor", "文安", "posthumous", "身后名"),
  ("c1", "正纲", "genealogy", "谱名", True),
  ("e1", "家麟", "genealogy", "谱名", True),
  ("e1", "石桥散人", "renamed", "晚年自号"),
  ("f1", "诗涵", "genealogy", "谱名", True),
  ("g1", "书言", "genealogy", "谱名", True),
]

PLACES = [
  ("village", "云家坳", "village", "江西省进贤县石桥镇云家坳",
   "清属南昌府进贤县；民国属江西省", 28.36, 116.21,
   "始祖定居地，村口有老槐。"),
  ("town", "石桥镇", "town", "江西省进贤县石桥镇",
   "旧称石桥市", 28.41, 116.30, "始祖原籍与长房聚居地。"),
  ("county", "进贤县", "county", "江西省南昌市进贤县",
   "宋崇宁二年置县", 28.39, 116.26, "旧谱多作‘进贤’。"),
  ("prefecture", "南昌府", "prefecture", "江西省南昌市",
   "明清南昌府", 28.68, 115.86, "府学科试地点。"),
  ("province", "江西省", "province", "江西省",
   "清江西省", 27.62, 115.89, "迁徙终点所在省。"),
  ("grave", "卧牛岗祖茔", "grave", "江西省进贤县石桥镇卧牛岗",
   "云氏祖茔，坐北朝南", 28.35, 116.24, "葬期与墓图主体。"),
  ("hall", "求真堂祠", "ancestral_hall", "江西省进贤县石桥镇云家坳",
   "光绪年间建", 28.37, 116.22, "祠堂、祭田与族规关联地点。"),
  ("other", "省城试馆", "other", "江西省南昌市",
   "旧时族子弟赴试寓所", 28.66, 115.85, "科举事件地点。"),
]

BRANCHES = [
  ("branch_b1", "长房·守拙公支", None, "守正传家诗书继世",
   "长房派语与谱级派语并用；始迁祖云守拙。"),
  ("branch_b2", "二房·承训公支", None, "承先启后仁厚立身",
   "二房以家训立族。"),
  ("branch_b3", "三房·怀清公支", None, "怀清履信勤俭兴宗",
   "三房世代行医，字辈与长房不同。"),
]

SOURCES = [
  ("src_genealogy", "genealogy_book", "《云氏示范宗谱》清光绪钞本",
   "云氏族人", "光绪六年", "上海图书馆（示范）", "",
   "《云氏示范宗谱》光绪钞本，卷三页十二。", "示范来源，非真实馆藏。"),
  ("src_gazetteer", "local_gazetteer", "《进贤县志》", "邑志局",
   "同治十年", "进贤县图书馆（示范）", "", "《进贤县志》卷八·人物。", ""),
  ("src_stele", "stele", "云氏始祖墓碑", "佚名", "光绪七年",
   "卧牛岗祖茔（示范）", "", "碑阴刻文：云公讳天禄之墓。", ""),
  ("src_oral", "oral", "族老口述记录", "云氏族人", "1985年",
   "云家坳（示范）", "", "1985 年族老口述录音整理稿。", ""),
  ("src_archive", "archive", "族学档案", "族学董事会", "民国十二年",
   "县档案馆（示范）", "", "族学章程及学生名册。", ""),
  ("src_photo", "photo", "家麟公遗像底片", "云氏家人", "1980年",
   "家族自藏（示范）", "", "家麟公晚年肖像。", ""),
  ("src_dna", "dna", "线粒体检测报告（示范）", "示例实验室", "2020年",
   "", "", "仅示范 source.type=dna，不用于亲缘结论。",
   "Y-DNA/常染色体挂钩功能暂缓，本条只证明来源类型可存。"),
  ("src_document", "document", "祀田契约钞件", "云氏族产管理委员会",
   "宣统元年", "家族自藏（示范）", "", "祀田契约钞件。", ""),
  ("src_other", "other", "族谱领字号簿", "修谱总局", "2014年",
   "家族自藏（示范）", "", "领谱字号：天字第一号至千字第十号。", ""),
]

DOCUMENTS = [
  ("preface", "云氏示范宗谱自序", "云家麟", "2014年", "第五修",
   "木本水源，谱所以明世系、辨昭穆也。旧谱毁于兵燹，存者仅钞本数卷。今合族重修，务存其真，疑似者宁阙勿滥。"),
  ("preface", "云氏示范宗谱他序", "李邦彦", "2014年", "第五修",
   "云氏世居进贤，耕读相承。其谱条例严整，尤重证据，可为乡里修谱之法。"),
  ("rule", "凡例", "修谱总局", "2014年", "第五修",
   "一、生卒以公历与旧谱原文并列；二、在世者Privacy分三级；三、无证据者列待考；四、嗣养赘改必注所自。"),
  ("regulation", "求真堂家训", "云承训", "民国三年", "第三修",
   "孝友传家，勤俭立身；读书明理，勿以富贵骄人。族中有争，先告祠长按谱理处。"),
  ("literature", "石桥杂咏三十首（选）", "云诗涵", "1998年", "第四修",
   "老槐荫里旧家门，石桥流水到云坳。一编残谱灯前校，不负先人遗教言。"),
  ("literature", "重修祠堂记", "云仁远", "2018年", "第五修",
   "祠始建于光绪年间，岁久倾圮。戊戌春合族鸠工，越三月而落成。"),
  ("contract", "祀田契约", "云氏族产管理委员会", "宣统元年", "第三修",
   "立契人云某，因族中祭祀需费，置田五亩，坐落卧牛岗下，租息供春秋二祭。"),
  ("contract", "分家书", "云正纲", "民国十六年", "第三修",
   "兄弟三分，田宅各执一契；祠产不分，仍归公有。"),
  ("edition_note", "第五修修次说明与捐资名目", "修谱总局", "2014年", "第五修",
   "第五修起于癸巳，成于甲午。捐资名目：云诗涵一千元、云仁远五百元、云勤修三百元。"),
  ("edition_note", "领谱字号簿说明", "修谱总局", "2014年", "第五修",
   "领谱字号天、地、玄、黄各若干号，每号登记领受人，防私印流散。"),
]

MIGRATIONS = [
  ("mig_founder", "person", "ancestor", "town", "village",
   "道光二十二年", "避乱", "由石桥镇迁云家坳，逐水而居。"),
  ("mig_d1", "person", "d1", "village", "province",
   "民国二十六年", "避乱", "经南昌府转省城。"),
  ("mig_e9", "person", "e9", "village", "county",
   "1985-04-12", "投亲", "先至进贤县城投族亲，后归里。"),
  ("mig_branch", "branch", "b2", "village", "county",
   "民国八年", "仕进", "二房因族学迁县城，支派遂分。"),
]

EVENTS = [
  ("ev_birth_ancestor", "person", "ancestor", "birth", "道光二年四月初八",
   "town", "始祖生。"),
  ("ev_death_ancestor", "person", "ancestor", "death", "光绪六年十一月十二日",
   "village", "始祖卒。"),
  ("ev_burial_ancestor", "person", "ancestor", "burial", "光绪七年三月",
   "grave", "葬卧牛岗，坐北朝南。"),
  ("ev_office_c1", "person", "c1", "examination", "光绪十七年",
   "prefecture", "府试补廪膳生。"),
  ("ev_office_d4", "person", "d4", "office", "民国十年",
   "county", "任族学主教。"),
  ("ev_honor_e1", "person", "e1", "honor", "1994年",
   "hall", "获县志办‘修谱先进个人’匾。"),
  ("ev_honor_lineage", "lineage", DEFAULT_LINEAGE_ID, "honor", "2014年",
   "hall", "第五修获族中嘉奖。"),
  ("ev_residence_f1", "person", "f1", "residence", "1985-09-01",
   "province", "迁居省城。"),
  ("ev_migration_d1", "person", "d1", "migration", "民国二十六年",
   "province", "避乱迁省城。"),
  ("ev_migration_branch", "branch", "b2", "migration", "民国八年",
   "county", "二房迁县城。"),
  ("ev_marriage_u1", "union", "u1", "marriage", "道光三年",
   "village", "始祖元配陈氏成婚。"),
  ("ev_annotation_book", "book", BOOK_SUBJECT, "annotation", "2014年",
   "hall", "第五修告成，附记凡例。"),
  ("ev_annotation_g1", "person", "g1", "annotation", "2020-06-18",
   "village", "据旧谱钞本与墓碑互证，校订始祖葬期。"),
  ("ev_no_date", "person", "e2", "annotation", None, None,
   "旧谱仅言‘早卒’，年月待考。"),
  ("ev_revision_demo", "person", "f1", "annotation", "2021-01-08",
   None, "初稿：待核。"),
]

CITATIONS = [
  ("person", "ancestor", "src_genealogy", "high", "birth_date",
   "卷一 p3：始祖讳天禄，道光二年四月初八生。"),
  ("person", "e3", "src_photo", "low", "portrait_attachment_id",
   "遗像背面题记，孤证存疑。"),
  ("event", "ev_burial_ancestor", "src_stele", "high", "date",
   "碑阴：光绪七年三月葬。"),
  ("event", "ev_office_c1", "src_gazetteer", "medium", "description",
   "县志卷八人物条。"),
  ("event", "ev_annotation_g1", "src_genealogy", "high", "description",
   "钞本卷三页十二：葬期作三月。"),
  ("event", "ev_annotation_g1", "src_archive", "high", "description",
   "族学档案另作二月；两说互斥，待人工裁定。"),
  ("union", "u1", "src_oral", "medium", "start_date",
   "族老口述：道光三年成婚。"),
  ("migration", "mig_founder", "src_gazetteer", "low", "route",
   "县志仅言‘自石桥来’。"),
  ("branch", "b1", "src_stele", "high", "founder_person_id",
   "碑文：长房守拙公支。"),
  ("lineage", DEFAULT_LINEAGE_ID, "src_genealogy", "high", "surname_origin",
   "卷首姓氏源流。"),
  ("book", BOOK_SUBJECT, "src_other", "medium", "note",
   "领谱字号簿。"),
  ("person", "dup1", "src_oral", "disputed", "father_id",
   "口述称属长房，族谱钞本未明。"),
]

LAYOUT_MARKUP = """〔卷〕云氏示范宗谱卷一
〔章〕始祖世家
盖闻木本水源，人之所自始也。〔注〕据旧谱钞本，始祖讳天禄，道光二年四月初八生。〔/注〕〔圈〕
〔耳〕卷一〔/耳〕
〔页〕
〔卷〕云氏示范宗谱卷二
〔章〕长房世系
二世祖讳守拙，〔标〕配李氏〔/标〕，生子三人。〔点〕
〔indent:2〕三世祖讳正纲，光绪十七年补廪膳生。〔批〕县志卷八可证。〔/批〕
"""


def build_main() -> Tuple[Dict[str, str], Dict[str, str]]:
  g = Genea(MAIN_DB, CLI)
  ids: Dict[str, str] = {}
  revs: Dict[str, int] = {}
  g.run(["db", "init"])

  g.json(["book", "update", "--name", "《云氏示范宗谱·第五修》",
          "--surname", "云", "--surname-origin",
          "示范谱例：云姓源流以谱首所载为据，勿作史实引用。",
          "--commandery", "琅琊郡望（示范）", "--hall", "求真堂",
          "--note", "全功能演示用虚构宗谱；人物、地名、事件皆合成。"])

  for key, name, ptype, modern, historical, lat, lng, note in PLACES:
    args = ["place", "add", "--name", name, "--type", ptype,
            "--modern", modern, "--historical", historical,
            "--lat", str(lat), "--lng", str(lng), "--note", note]
    ids[key] = g.json(args)["id"]

  for key, name, parent, poem, note in BRANCHES:
    args = ["branch", "add", "--name", name, "--gen-char", poem[0],
            "--note", note]
    if parent:
      args += ["--parent", ids[parent]]
    ids[key] = g.json(args)["id"]

  g.json(["poem", "set", "--text", "天地玄黄宇宙洪荒", "--start", "1"])
  for key, _, _, poem, _ in BRANCHES:
    g.json(["poem", "set", "--branch", ids[key], "--text", poem,
            "--start", "2"])

  for spec in PERSONS:
    add_person(g, spec, ids, revs)

  for variant in NAME_VARIANTS:
    key, name, ntype, note = variant[:4]
    primary = len(variant) > 4 and variant[4]
    args = ["person", "name", "add", "--person", ids[key], "--name", name,
            "--type", ntype, "--note", note]
    if primary:
      args += ["--primary"]
    g.json(args)

  for key, founder in (("branch_b1", "b1"), ("branch_b2", "b2"),
                       ("branch_b3", "b3")):
    patch = {"founder_person_id": ids[founder], "rev": 1}
    g.json(["branch", "update", ids[key], "--json", jdump(patch)])

  # 由 parent/mother 自动补全结合关系；显式特殊结合先建，避免重复。
  explicit = {
    ("b1", "b1_w1"): ("marriage", "active", "1", "b1_w1", ""),
    ("b1", "b1_c1"): ("concubinage", "active", None, "b1_c1", "侧室。"),
    ("b1", "b1_w2"): ("remarriage", "dissolved", "2", "b1_w2", "继室；后离异。"),
    ("b2", "b2_w1"): ("marriage", "active", "1", "b2_w1", ""),
    ("b2", "b2_w2"): ("remarriage", "active", "2", "b2_w2", "继室。"),
    ("b3", "b3_w1"): ("marriage", "active", "1", "b3_w1", ""),
    ("f6_h", "f6"): ("marriage", "active", "1", "f6", "林志远入赘云氏，子女从母姓。"),
  }
  explicit_pairs = set(explicit)
  for idx, ((a, b), (utype, status, seq, _, note)) in enumerate(explicit.items(), 1):
    members = f"{ids[a]}:husband,{ids[b]}:wife"
    if utype == "concubinage":
      members = f"{ids[a]}:husband,{ids[b]}:concubine"
    args = ["union", "add", "--type", utype, "--status", status,
            "--member", members, "--note", note]
    if seq:
      args += ["--sequence", seq]
    made = g.json(args)
    ids[f"u{idx}"] = made["id"]
    if a == "b1" and b == "b1_w1":
      ids["u1"] = made["id"]

  pairs = set()
  for spec in PERSONS:
    if spec.get("father") and spec.get("mother"):
      pairs.add((spec["father"], spec["mother"]))
  auto = sorted(pairs - explicit_pairs)
  for j, (a, b) in enumerate(auto, 1):
    if a not in ids or b not in ids:
      continue
    args = ["union", "add", "--type", "marriage", "--status", "active",
            "--member", f"{ids[a]}:husband,{ids[b]}:wife",
            "--note", "示范谱自动补全的夫妇结合，供亲子一致性校验。"]
    ids[f"ua{j}"] = g.json(args)["id"]

  # b4 的外亲结合（承婉适林氏）不在自动父子对里，单独建。
  ids["u_b4"] = g.json([
    "union", "add", "--type", "marriage", "--status", "active",
    "--member", f"{ids['b4_h']}:husband,{ids['b4']}:wife",
    "--note", "长女承婉适林氏，外亲一支附谱末。"
  ])["id"]

  for key, stype, subject_key, etype, date, place, desc in EVENTS:
    args = ["event", "add", "--subject-type", stype, "--type", etype,
            "--description", desc]
    if stype == "book":
      subject = BOOK_SUBJECT
    elif stype == "lineage":
      subject = BOOK_SUBJECT
    elif stype == "branch":
      subject = ids["branch_" + subject_key]
    elif stype == "union":
      subject = ids[subject_key]
    else:
      subject = ids[subject_key]
    args += ["--subject", subject]
    if date:
      args += ["--date", normalize_date(date)]
    if place:
      args += ["--place", ids[place]]
    ids[key] = g.json(args)["id"]

  revision_event = ids["ev_revision_demo"]
  g.json(["--actor", "agent-demo", "--reason", "据钞本校订",
          "event", "update", revision_event, "--rev", "1",
          "--json", jdump({"description": "校订后：葬期互证完成。"})])
  g.json(["--actor", "agent-demo", "--reason", "演示回退",
          "event", "revert", revision_event, "--to", "2"])
  ids["ev_revision_demo_final"] = revision_event

  for key, stype, title, author, year_text, repo, uri, citation, note in SOURCES:
    args = ["source", "add", "--type", stype, "--title", title]
    for flag, value in (("--author", author), ("--year", year_text),
                        ("--repository", repo), ("--uri", uri),
                        ("--citation", citation), ("--note", note)):
      if value:
        args += [flag, value]
    ids[key] = g.json(args)["id"]

  # 迁徙先建，引文才能挂到 migration 主体。
  for key, stype, subject_key, from_key, to_key, date, reason, route in MIGRATIONS:
    subject = ids["branch_" + subject_key] if stype == "branch" else ids[subject_key]
    args = ["migration", "add", "--subject-type", stype,
            "--subject", subject]
    if from_key:
      args += ["--from", ids[from_key]]
    args += ["--to", ids[to_key], "--date", normalize_date(date), "--reason", reason,
             "--route", route]
    ids[key] = g.json(args)["id"]

  for stype, subject_key, source_key, confidence, locator, note in CITATIONS:
    if stype == "branch":
      subject = ids["branch_" + subject_key]
    elif stype == "lineage":
      subject = DEFAULT_LINEAGE_ID
    elif stype == "book":
      subject = BOOK_SUBJECT
    elif stype == "event":
      subject = ids[subject_key]
    elif stype == "union":
      subject = ids["u1"]
    elif stype == "migration":
      subject = ids[subject_key]
    else:
      subject = ids[subject_key]
    args = ["citation", "add", "--subject-type", stype, "--subject", subject,
            "--source", ids[source_key], "--confidence", confidence,
            "--locator", locator, "--note", note]
    ids[f"cit_{stype}_{subject_key}_{confidence}"] = g.json(args)["id"]

  for idx, (dtype, title, author, date_text, edition, content) in enumerate(DOCUMENTS, 1):
    args = ["document", "add", "--type", dtype, "--title", title,
            "--author", author, "--date", date_text, "--edition", edition,
            "--content", content, "--seq", str(idx)]
    ids[f"doc{idx}"] = g.json(args)["id"]

  # 附件：源文件可复现，内容按 sha256 落盘，元数据直接写入 attachment 表。
  assets = [
    ("portrait_ancestor", "portrait", "person", "ancestor", "遗像",
     "portrait_paint", "云天禄遗像.png", "image/png"),
    ("portrait_e1", "portrait", "person", "e1", "像赞：一生谨慎，校谱不倦。",
     "portrait_paint", "云家麟遗像.png", "image/png"),
    ("scan_old", "document_scan", "book", BOOK_SUBJECT, "光绪钞本卷三扫描件",
     "scan_paint", "旧谱钞本扫描.png", "image/png"),
    ("photo_hall", "photo", "place", "hall", "求真堂祠现状照片",
     "photo_paint", "求真堂祠照片.png", "image/png"),
    ("other_seal", "other", "document", "doc1", "修谱印章拓片",
     "other_paint", "印章拓片.png", "image/png"),
  ]
  painters = {"portrait_paint": portrait_paint, "scan_paint": scan_paint,
              "photo_paint": photo_paint, "other_paint": other_paint}
  con = sqlite3.connect(str(MAIN_DB))
  for idx, (key, kind, subject_type, subject_key, caption, painter_name,
            filename, mime) in enumerate(assets, 1):
    src = SRC / filename
    write_png(src, 160, 200, painters[painter_name], idx)
    data = src.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    dest = DEMO / "attachments" / sha
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(data)
    aid = ulid(1000 + idx)
    con.execute(
      "INSERT INTO attachment(id,kind,filename,mime,sha256,size_bytes,"
      "subject_type,subject_id,caption) VALUES(?,?,?,?,?,?,?,?,?)",
      (aid, kind, filename, mime, sha, len(data), subject_type,
       ids.get(subject_key, subject_key), caption))
    # 先落盘再让 CLI 开新连接写 person.portrait_attachment_id，避免
    # 未提交写锁导致 “database is locked”。
    con.commit()
    ids[key] = aid
    if subject_type == "person":
      patch = {"portrait_attachment_id": aid, "rev": revs[subject_key]}
      updated = g.json(["person", "update", ids[subject_key],
                        "--json", jdump(patch)])
      revs[subject_key] = updated.get("rev", revs[subject_key] + 1)
  con.commit()
  con.close()

  # 显式演示 agent 可写接口：一个批处理里混合 update 与查询。
  g.batch([
    ["person", "update", ids["f1"], "--json",
     jdump({"note": "批处理校订：电子谱由云书言维护。", "rev": revs["f1"]})],
    ["person", "show", ids["f1"]],
    ["event", "history", revision_event],
  ], actor="demo-agent", reason="展示 stdin 批处理写入")

  (DEMO / "layout-demo.txt").write_text(LAYOUT_MARKUP, encoding="utf-8")
  return ids, revs


def export_artifacts(ids: Dict[str, str]) -> None:
  g = Genea(MAIN_DB, CLI)
  for style in ("pedigree", "descendant", "hourglass", "wufu",
                "european", "soviet"):
    g.run(["io", "export", "chart", "--style", style, "--person", ids["ancestor"],
           "--depth", "8", "--out", str(OUT / f"chart-{style}.svg")], fmt=None)

  for template in ("register", "genealogy", "biography"):
    g.run(["io", "export", "book", "--template", template, "--paper", "a4",
           "--out", str(OUT / f"book-{template}.html")], fmt=None)
  g.run(["io", "export", "book", "--template", "genealogy", "--paper", "16k",
         "--landscape", "--respect-privacy", "--out",
         str(OUT / "book-genealogy-private-16k.html")], fmt=None)

  for preset in ("guji_classic", "plain_modern"):
    g.run(["io", "export", "layout", "--source", str(DEMO / "layout-demo.txt"),
           "--preset", preset, "--title", "云氏示范宗谱", "--volume", "卷一",
           "--out", str(OUT / f"layout-{preset}.svg")], fmt=None)
  g.run(["io", "export", "layout", "--source", str(DEMO / "layout-demo.txt"),
         "--preset", "guji_classic", "--title", "云氏示范宗谱", "--volume", "卷一",
         "--out", str(OUT / "layout-classic.pdf"), "--pdf"], fmt=None)

  for version in ("5.5.1", "7.0"):
    g.run(["io", "export", "gedcom", "--gedcom-version", version,
           "--submitter", "云书言（示范）",
           "--out", str(OUT / f"demo-{version}.ged")], fmt=None)

  # 7.0 回导：验证 SOUR/SCHMA 证据链不丢（仅日期原文保留产生 warning）。
  reimport_db = OUT / "gedcom-reimport.db"
  for suffix in ("", "-wal", "-shm"):
    p = Path(str(reimport_db) + suffix)
    if p.exists():
      p.unlink()
  rg = Genea(reimport_db, CLI)
  rg.run(["db", "init"])
  (OUT / "gedcom-import.json").write_text(
    rg.run(["io", "import", "gedcom", str(OUT / "demo-7.0.ged"),
            "--surname", "云"], fmt="json").stdout, encoding="utf-8")

  g.run(["io", "export", "tree", "--person", ids["ancestor"], "--depth", "8",
         "--tree-format", "mermaid", "--out", str(OUT / "tree.mmd")], fmt=None)
  g.run(["io", "export", "tree", "--person", ids["ancestor"], "--depth", "8",
         "--tree-format", "dot", "--out", str(OUT / "tree.dot")], fmt=None)

  (OUT / "validation-main.json").write_text(
    g.text(["io", "validate", "--format", "json"], check=False), encoding="utf-8")
  (OUT / "poem-check-book.json").write_text(
    g.text(["poem", "check", "--format", "json"], check=False), encoding="utf-8")
  for key in ("branch_b1", "branch_b2", "branch_b3"):
    (OUT / f"poem-check-{key}.json").write_text(
      g.text(["poem", "check", "--branch", ids[key], "--start", "2",
              "--format", "json"], check=False), encoding="utf-8")
  (OUT / "document-search.json").write_text(
    g.text(["document", "search", "--query", "祠堂", "--format", "json"]),
    encoding="utf-8")
  (OUT / "relation-sample.json").write_text(
    g.text(["person", "relation", ids["g1"], ids["ancestor"],
            "--format", "json"]), encoding="utf-8")
  (OUT / "event-history.json").write_text(
    g.text(["event", "history", ids["ev_revision_demo"],
            "--format", "json"]), encoding="utf-8")

  backup_dir = OUT / "backup"
  if backup_dir.exists():
    shutil.rmtree(backup_dir)
  g.run(["db", "backup", "--out", str(backup_dir)], fmt=None)
  restore_db = OUT / "restored.db"
  for suffix in ("", "-wal", "-shm"):
    p = Path(str(restore_db) + suffix)
    if p.exists():
      p.unlink()
  rg = Genea(restore_db, CLI)
  rg.run(["db", "restore", "--from", str(backup_dir)], fmt=None)
  (OUT / "restore-check.json").write_text(
    rg.text(["person", "list", "--limit", "200", "--format", "json"]),
    encoding="utf-8")


def build_validation_cases() -> None:
  """生成故意违反各条校验规则的独立反例库，不污染主示范谱。"""
  g = Genea(VALID_DB, CLI)
  g.run(["db", "init"])
  ids: Dict[str, str] = {}

  def add(name: str, given: str, birth: Optional[str] = None,
          death: Optional[str] = None, gender: str = "unknown",
          father: Optional[str] = None, mother: Optional[str] = None,
          generation: Optional[int] = None, birth_order: Optional[int] = None):
    args = ["person", "add", "--family-name", name, "--given-name", given,
            "--gender", gender]
    if birth:
      args += ["--birth", birth]
    if death:
      args += ["--death", death]
    if father:
      args += ["--father", ids[father]]
    if mother:
      args += ["--mother", ids[mother]]
    if generation is not None:
      args += ["--generation", str(generation)]
    if birth_order is not None:
      args += ["--birth-order", str(birth_order)]
    out = g.json(args)
    ids[given] = out["id"]
    return out["id"]

  # R1 出生晚于卒年；R9 性别未登记；R10 生年缺失；R12 原文无法换算。
  add("云", "错年月", "1930-05-01", "1920-01-01")
  add("云", "无性别")
  add("云", "无生年")
  add("云", "怪日期", "传为甲辰年冬某日")

  # R2 父母过幼；R3 子女出生时母亲过老；R4 自指父母；R11 世系环。
  father = add("云", "少父", "1910-01-01", gender="male")
  mother = add("李", "少母", "1912-01-01", gender="female")
  add("云", "早 child", "1915-01-01", father="少父", mother="少母")
  old_mother = add("李", "老母", "1850-01-01", "1855-01-01", gender="female")
  old_father = add("云", "老父", "1848-01-01", "1849-01-01", gender="male")
  add("云", "晚 child", "1930-01-01", father="老父", mother="老母")
  # 自指与环需绕过服务层预检，直接写库。
  con = sqlite3.connect(str(VALID_DB))
  con.execute("UPDATE person SET father_id=id WHERE id=?", (ids["无性别"],))
  con.execute("UPDATE person SET father_id=? WHERE id=?",
              (ids["少父"], ids["老父"]))
  con.execute("UPDATE person SET father_id=? WHERE id=?",
              (ids["老父"], ids["少父"]))
  con.commit()

  # R5 同名同年；R14 排行断层；R8 有父母无世代序号。
  add("云", "同名", "1901-03-03")
  add("云", "同名", "1901-08-08")
  add("云", "行父", "1900-01-01", gender="male")
  add("李", "行母", "1902-01-01", gender="female")
  add("云", "长兄", "1920-01-01", father="行父", mother="行母", birth_order=1)
  add("云", "三弟", "1926-01-01", father="行父", mother="行母", birth_order=3)
  add("云", "无世代", "1940-01-01", father="少父", mother="少母")

  # R6 配偶性别相同；R7 父母字段与结合不一致。
  male_a = add("云", "男甲", "1900-01-01", gender="male")
  male_b = add("云", "男乙", "1900-01-01", gender="male")
  # 服务层会拒绝“男妻”，故直接写库构造 R6 反例。
  same_sex_union = ulid(9001)
  con.execute("INSERT INTO \"union\"(id,type,status,rev) VALUES(?,?,?,?)",
              (same_sex_union, "marriage", "active", 1))
  con.execute("INSERT INTO union_member(union_id,person_id,role) VALUES(?,?,?)",
              (same_sex_union, male_a, "husband"))
  con.execute("INSERT INTO union_member(union_id,person_id,role) VALUES(?,?,?)",
              (same_sex_union, male_b, "wife"))
  con.commit()
  add("云", "孤儿", "1950-01-01", father="少父", mother="少母")

  # R13 葬期早于卒期；R16 无证据；R17 两条高置信互斥引用。
  ev = g.json(["event", "add", "--subject-type", "person",
               "--subject", ids["错年月"], "--type", "burial",
               "--date", "1910-01-01"])
  src_a = g.json(["source", "add", "--type", "genealogy_book",
                  "--title", "高置信谱本甲"])["id"]
  src_b = g.json(["source", "add", "--type", "archive",
                  "--title", "高置信档案乙"])["id"]
  g.json(["citation", "add", "--subject-type", "event", "--subject", ev["id"],
          "--source", src_a, "--confidence", "high",
          "--note", "甲说：葬于正月。"])
  g.json(["citation", "add", "--subject-type", "event", "--subject", ev["id"],
          "--source", src_b, "--confidence", "high",
          "--note", "乙说：葬于六月，与甲说互斥。"])

  (OUT / "validation-all-rules.json").write_text(
    g.text(["io", "validate", "--format", "json"], check=False), encoding="utf-8")


def main() -> int:
  prepare_dirs()
  ids, _ = build_main()
  export_artifacts(ids)
  build_validation_cases()
  print(json.dumps({
    "status": "ok",
    "main_db": str(MAIN_DB),
    "validation_db": str(VALID_DB),
    "artifacts": str(OUT),
    "cli": str(CLI),
  }, ensure_ascii=False, indent=2))
  return 0


if __name__ == "__main__":
  sys.exit(main())
