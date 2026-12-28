"""Строки веществ — одно чтение data/materials.csv для всех генераторов.

Агрегатное состояние — не столбец, а два числа подвижности строки (решение 536): без текучести и
диффузии вещество стоит, с текучестью сыплется, с обеими течёт, с одной диффузией летит. `phase` —
выведенный ключ: «solid» — стоит или сыплется, «liquid» — течёт, «gas» — летит. Воздух (строка 0) —
среда по умолчанию, газ по построению.

Осыпь — чем стоящее вещество становится без опоры — строка выведенная: её пишет `rubble_of` из
строки целого, руками её в таблице нет. Выведенные строки идут после рукописных, в их порядке;
номер вещества — место строки в списке `load()`.

Не генератор: глоб `tools/gen_*.py` его не берёт; tables_fresh копирует весь tools/.
"""

import csv
import math
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV_PATH = os.path.join(REPO, "data", "materials.csv")

# объём атома (субвокселя 0,25 м)
ATOM_M3 = 0.25 ** 3

RUBBLE_PREFIX = "rubble_"
# насыпная плотность: куча обломков на четверть пуста
RUBBLE_DENSITY = 0.75
# осыпь темнее целого: обвал читается на фоне стены
RUBBLE_ALBEDO = 0.85
# обломок держит восьмую часть твёрдости целого, но не меньше восьми джоулей на атом: ниже этого
# пола порог удара падает, и обход каждого удара достаёт дальше
RUBBLE_HARDNESS_DIV = 8
RUBBLE_HARDNESS_MIN = 8


def die(msg):
    sys.stderr.write("mat_rows: " + msg + "\n")
    sys.exit(1)


def phase_of(row_id, flow, diffusion):
    if row_id == 0 or (diffusion > 0.0 and flow <= 0.0):
        return "gas"
    return "liquid" if diffusion > 0.0 else "solid"


def hardness_j(density, chip_mps):
    """Твёрдость, Дж на атом: ½·m_атома·v² от скорости скола."""
    return min(65535, int(round(0.5 * density * ATOM_M3 * chip_mps ** 2)))


def stands(row):
    return float(row["flow"]) == 0.0 and float(row["diffusion"]) == 0.0


def _num(x):
    return ("%.3f" % x).rstrip("0").rstrip(".") or "0"


def rubble_of(base):
    r = dict(base)
    r["name"] = RUBBLE_PREFIX + base["name"]
    density = float(base["density_kg_m3"]) * RUBBLE_DENSITY
    r["density_kg_m3"] = _num(density)
    for c in ("albedo_r", "albedo_g", "albedo_b"):
        r[c] = _num(float(base[c]) * RUBBLE_ALBEDO)
    hard = max(RUBBLE_HARDNESS_MIN,
               hardness_j(float(base["density_kg_m3"]), float(base["chip_mps"]))
               // RUBBLE_HARDNESS_DIV)
    r["chip_mps"] = "%.4f" % math.sqrt(2.0 * hard / (density * ATOM_M3))
    if hardness_j(density, float(r["chip_mps"])) != hard:
        die("%s: скорость скола осыпи не возвращает твёрдость %d" % (r["name"], hard))
    # сыплется лавиной, изгибной волны и прозрачности у кучи нет, шаг по ней — шаг по щебню
    r["flow"] = "1.0"
    r["diffusion"] = "0"
    r["loss_e3"] = "1000"
    r["light_transparent"] = "0"
    r["sight_att_e3"] = "65535"
    r["step"] = "step_rubble"
    r["note"] = "осыпь строки %s — выведена, tools/mat_rows.py" % base["name"]
    return r


def load():
    with open(CSV_PATH, encoding="utf-8", newline="") as fh:
        rows = list(csv.DictReader(fh))
    names = set()
    for i, r in enumerate(rows):
        if int(r["id"]) != i:
            die("row %d declares id %s — materials.csv must be dense and in id order" % (i, r["id"]))
        if r["name"] in names:
            die("duplicate name %r" % r["name"])
        names.add(r["name"])
    out = list(rows)
    for i, r in enumerate(rows):
        if i == 0 or not stands(r):
            continue
        twin = rubble_of(r)
        if twin["name"] in names:
            die("%s написана руками — осыпь стоящего вещества выводится" % twin["name"])
        names.add(twin["name"])
        out.append(twin)
    for i, r in enumerate(out):
        r["id"] = str(i)
        r["phase"] = phase_of(i, float(r["flow"]), float(r["diffusion"]))
    return out
