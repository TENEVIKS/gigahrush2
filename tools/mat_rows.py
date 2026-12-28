"""Строки веществ — одно чтение data/materials.csv для всех генераторов.

Агрегатное состояние — не столбец, а два числа подвижности строки (решение 536): без текучести и
диффузии вещество стоит, с текучестью сыплется, с обеими течёт, с одной диффузией летит. `phase` —
выведенный ключ: «solid» — стоит или сыплется, «liquid» — течёт, «gas» — летит. Воздух (строка 0) —
среда по умолчанию, газ по построению.

Не генератор: глоб `tools/gen_*.py` его не берёт; tables_fresh копирует весь tools/.
"""

import csv
import os

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV_PATH = os.path.join(REPO, "data", "materials.csv")


def phase_of(row_id, flow, diffusion):
    if row_id == 0 or (diffusion > 0.0 and flow <= 0.0):
        return "gas"
    return "liquid" if diffusion > 0.0 else "solid"


def load():
    with open(CSV_PATH, encoding="utf-8", newline="") as fh:
        rows = list(csv.DictReader(fh))
    for i, r in enumerate(rows):
        r["phase"] = phase_of(i, float(r["flow"]), float(r["diffusion"]))
    return rows
