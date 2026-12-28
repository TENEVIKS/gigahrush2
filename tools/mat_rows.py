"""Строки веществ — одно чтение data/materials.csv для всех генераторов.

Агрегатное состояние — не столбец, а два числа подвижности строки (решение 536): без текучести и
диффузии вещество стоит, с текучестью сыплется, с обеими течёт, с одной диффузией летит. `phase` —
выведенный ключ: «solid» — стоит или сыплется, «liquid» — течёт, «gas» — летит. Воздух (строка 0) —
среда по умолчанию, газ по построению.

Осыпь — чем стоящее вещество становится без опоры — строка выведенная: её пишет `rubble_of` из
строки целого, руками её в таблице нет. Выведенные строки идут после рукописных, в их порядке;
номер вещества — место строки в списке `load()`.

Превращения — матрица «вещество × вид энергии», data/transitions.csv (решение 535): в клетке три
числа — стойкость, срок несения, остаток. Строка без вида — собственный распад вещества (срок и
остаток); вид `blast` — продукт взрыва наполнения. Срок несения больше нуля — вещество остаётся собой,
несёт энергию остатка и выпускает его в пустой кубик рядом: строку «X несёт K» (`X_on_k`) пишет
`carrier_of`, руками её в таблице нет. Осыпь и «несёт» наследуют клетки целого.

Не генератор: глоб `tools/gen_*.py` его не берёт; tables_fresh копирует весь tools/.
"""

import csv
import math
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV_PATH = os.path.join(REPO, "data", "materials.csv")
MATRIX_PATH = os.path.join(REPO, "data", "transitions.csv")

MATRIX_COLS = ["material", "energy", "resist", "carry_s", "residue", "note"]
# закрытый словарь видов энергии (решение 312); порядок — номер вида
KINDS = ("KINETIC", "ENERGY", "FIRE", "PSI", "CHEMISTRY", "RADIATION", "BIO", "COLD")
BLAST = "blast"
AIR = "air"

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


def carrier_of(base, residue, kind):
    r = dict(base)
    r["name"] = "%s_on_%s" % (base["name"], kind.lower())
    # тело — от целого, энергия, сила и свечение — от остатка, который оно выпускает
    for c in ("dmg_channel", "dmg_hps", "emissive_e3"):
        r[c] = residue[c]
    for c in ("albedo_r", "albedo_g", "albedo_b"):
        r[c] = _num(0.5 * (float(base[c]) + float(residue[c])))
    r["note"] = "строка %s несёт %s — выведена, tools/mat_rows.py" % (base["name"], kind)
    return r


def _matrix(names):
    with open(MATRIX_PATH, encoding="utf-8", newline="") as fh:
        reader = csv.DictReader(fh)
        if reader.fieldnames != MATRIX_COLS:
            die("transitions.csv: header must be %s" % ",".join(MATRIX_COLS))
        rows = list(reader)
    cells, decay, blast = {}, {}, {}
    for k, r in enumerate(rows):
        line = k + 2
        mat, kind, res = r["material"].strip(), r["energy"].strip(), r["residue"].strip()
        if mat not in names or mat == AIR:
            die("transitions.csv:%d: material %r is not a row of materials.csv" % (line, mat))
        if not res:
            die("transitions.csv:%d: residue is empty" % line)
        if kind == BLAST:
            if r["resist"].strip() or r["carry_s"].strip() or mat in blast:
                die("transitions.csv:%d: blast names one residue and nothing else" % line)
            blast[mat] = res
        elif kind == "":
            if r["resist"].strip() or mat in decay:
                die("transitions.csv:%d: own decay is one row: carry_s and residue" % line)
            term = float(r["carry_s"])
            if not term > 0.0:
                die("transitions.csv:%d: own decay needs carry_s > 0" % line)
            decay[mat] = (term, res)
        else:
            if kind not in KINDS:
                die("transitions.csv:%d: energy %r (want %s)" % (line, kind, "/".join(KINDS)))
            resist, carry = float(r["resist"]), float(r["carry_s"] or 0)
            if not resist > 0.0 or carry < 0.0:
                die("transitions.csv:%d: resist > 0 and carry_s >= 0" % line)
            if any(c[0] == kind for c in cells.get(mat, ())):
                die("transitions.csv:%d: second cell %s x %s" % (line, mat, kind))
            cells.setdefault(mat, []).append((kind, resist, carry, res))
    return cells, decay, blast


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
    cells, decay, blast = _matrix(names)
    out = list(rows)
    for r in rows:
        r["_cells"] = list(cells.get(r["name"], ()))
        r["_decay"] = decay.get(r["name"])
        r["_blast"] = blast.get(r["name"])
        r["_emits"] = None
        r["_spent"] = None
    for i, r in enumerate(rows):
        if i == 0 or not stands(r):
            continue
        twin = rubble_of(r)
        if twin["name"] in names:
            die("%s написана руками — осыпь стоящего вещества выводится" % twin["name"])
        names.add(twin["name"])
        # та же энергия второй раз вещества не оставляет: клетка, чей остаток — сама эта осыпь, даёт воздух
        twin["_cells"] = [(k, res, carry, AIR if to == twin["name"] else to)
                          for (k, res, carry, to) in r["_cells"]]
        twin["_decay"] = None
        out.append(twin)
    by_name = {r["name"]: r for r in out}
    for r in out:
        for (kind, _, _, to) in r["_cells"]:
            if to not in by_name:
                die("%s x %s: residue %r is not a material" % (r["name"], kind, to))
        for to in (r["_decay"][1] if r["_decay"] else None, r["_blast"]):
            if to is not None and to not in by_name:
                die("%s: residue %r is not a material" % (r["name"], to))
    # клетка для генератора: (вид, стойкость, во что, тратит ли отдавшего); срок ноль — принявший дальше
    # не несёт, и отдавший тратится (решение 494)
    for r in list(out):
        if sum(1 for c in r["_cells"] if c[2] > 0.0) > 1:
            die("%s: два срока несения у одного вещества" % r["name"])
        made = []
        for (kind, resist, carry, to) in r["_cells"]:
            if carry <= 0.0:
                made.append((kind, resist, to, True))
                continue
            residue = by_name[to]
            if residue["dmg_channel"].strip().upper() != kind:
                die("%s x %s: срок несения есть, а остаток %s этой энергии не даёт"
                    % (r["name"], kind, to))
            c = carrier_of(r, residue, kind)
            if c["name"] in by_name:
                die("%s написана руками — строка «несёт» выводится" % c["name"])
            c["_cells"] = [(k, res, t, True) for (k, res, cr, t) in r["_cells"] if k != kind]
            c["_decay"] = (carry, to)
            c["_emits"] = to if residue["_decay"] else None
            c["_spent"] = r["name"]
            by_name[c["name"]] = c
            out.append(c)
            made.append((kind, resist, c["name"], False))
        r["_cells"] = made
    for r in out:
        if r["_spent"] is None and r["dmg_channel"].strip():
            r["_spent"] = r["_decay"][1] if r["_decay"] else AIR
        # сроки без кругов: цепочка распадов обязана кончиться
        seen, cur = set(), r
        while cur["_decay"]:
            if cur["name"] in seen:
                die("%s: распад ходит по кругу" % r["name"])
            seen.add(cur["name"])
            cur = by_name[cur["_decay"][1]]
    for i, r in enumerate(out):
        r["id"] = str(i)
        r["phase"] = phase_of(i, float(r["flow"]), float(r["diffusion"]))
    return out
