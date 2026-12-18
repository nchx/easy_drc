#!/usr/bin/env python3
from __future__ import annotations

import argparse
import csv
import math
import statistics
import sys
from collections import Counter, defaultdict
from pathlib import Path


FIELDS = (
    "board", "layer", "view", "mode", "scale", "x", "y",
    "first_ms", "p50_ms", "p95_ms", "triangles", "calls",
    "upload_delta", "refinements", "changed_pixels", "mask_diff",
    "filled", "ready_ms", "stall_ms", "bind_ms", "initial_jobs",
)
VIEWS = ("full", "arc", "mirror")
MODES = ("blocks", "adaptive")
METRICS = FIELDS[4:]
CAMERA = ("scale", "x", "y")
TIMING = ("first_ms", "p50_ms", "p95_ms", "ready_ms", "stall_ms", "bind_ms")
WORK = ("triangles", "calls", "upload_delta", "refinements", "initial_jobs")
PIXEL = ("changed_pixels", "mask_diff", "filled")
EXPECTED_ROWS = 48
EXPECTED_PAIRS = 8


def md_code(value: object) -> str:
    text = str(value).replace("\n", " ").replace("|", "\\|")
    return f"`{text}`" if "`" not in text else f"`` {text} ``"


def md_cell(value: object) -> str:
    return str(value).replace("\n", " ").replace("|", "\\|")


def key_text(key: tuple[str, str, str, str]) -> str:
    return " / ".join(key)


def fmt(value: float | None) -> str:
    if value is None:
        return "—"
    if not math.isfinite(value):
        return str(value)
    if value != 0 and abs(value) < 1e-4:
        return f"{value:.6g}"
    if abs(value - round(value)) < 1e-9:
        return f"{int(round(value)):,}"
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("", "-0") else text


def arrow(blocks: float | None, adaptive: float | None) -> str:
    if blocks is None and adaptive is None:
        return "—"
    return f"{fmt(blocks)} → {fmt(adaptive)}"


def table(
    headers: tuple[str, ...] | list[str],
    rows: list[list[str]],
    right_from: int | None = None,
) -> list[str]:
    aligns = [
        "---:" if right_from is not None and i >= right_from else "---"
        for i in range(len(headers))
    ]
    return [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join(aligns) + " |",
        *("| " + " | ".join(row) + " |" for row in rows),
    ]


def new_stats(path: str) -> dict[str, object]:
    return {
        "path": path, "ok": False, "rows": 0, "unique": 0,
        "blank_lines": 0, "blank_fields": 0, "whitespace": 0,
        "bad": 0, "dup": 0, "missing": 0, "pixel": 0,
    }


def parse_file(
    path: str,
    file_index: int,
    issues: list[tuple[str, int | None, int | None, str]],
) -> tuple[dict[str, object], list[dict[str, object]]]:
    stats = new_stats(path)
    records: list[dict[str, object]] = []
    issue_start = len(issues)

    def issue(kind: str, line: int | None, detail: str) -> None:
        issues.append((kind, file_index, line, detail))

    try:
        with Path(path).open("r", encoding="utf-8-sig", newline="") as handle:
            reader = csv.reader(handle)
            raw_header = next(reader, None)
            if raw_header is None:
                issue("读取/表头", None, "文件为空，缺少表头")
                return stats, []

            header = [name.strip() for name in raw_header]
            padded_header = [
                i for i, name in enumerate(raw_header)
                if name != name.strip() and name != ""
            ]
            if padded_header:
                stats["whitespace"] = len(padded_header)
                columns = ", ".join(
                    header[i] or f"第 {i + 1} 列" for i in padded_header
                )
                issue("空白", 1, f"表头首尾空白 {columns}")

            missing_header = [name for name in FIELDS if name not in header]
            duplicate_header = [name for name in FIELDS if header.count(name) > 1]
            if missing_header or duplicate_header:
                parts = []
                if missing_header:
                    parts.append("缺少字段 " + ", ".join(missing_header))
                if duplicate_header:
                    parts.append("重复字段 " + ", ".join(duplicate_header))
                issue("读取/表头", 1, "；".join(parts))
                return stats, []

            extra_header = [
                f"第 {i + 1} 列({header[i] or '空'})"
                for i, name in enumerate(header)
                if name not in FIELDS
            ]
            if extra_header:
                stats["bad"] = int(stats["bad"]) + 1
                issue("格式", 1, "表头含额外或空列 " + ", ".join(extra_header))

            col = {name: header.index(name) for name in FIELDS}
            expected_width = len(raw_header)
            seen_keys: dict[tuple[str, str, str, str], int] = {}

            for row in reader:
                line = reader.line_num
                if not row or all(not cell.strip() for cell in row):
                    stats["blank_lines"] = int(stats["blank_lines"]) + 1
                    issue("空白", line, "空行")
                    continue

                stats["rows"] = int(stats["rows"]) + 1
                if len(row) != expected_width:
                    stats["bad"] = int(stats["bad"]) + 1
                    issue("格式", line, f"列数为 {len(row)}，表头为 {expected_width} 列")

                data: dict[str, str] = {}
                empty_fields: list[str] = []
                padded_fields: list[str] = []
                for name in FIELDS:
                    pos = col[name]
                    if pos < len(row):
                        raw_value = row[pos]
                        text = raw_value.strip()
                        data[name] = text
                        if text == "":
                            empty_fields.append(name)
                        elif raw_value != text:
                            padded_fields.append(name)
                    else:
                        data[name] = ""

                if empty_fields:
                    stats["blank_fields"] = int(stats["blank_fields"]) + len(empty_fields)
                    issue("空白", line, "空字段 " + ", ".join(empty_fields))
                if padded_fields:
                    stats["whitespace"] = int(stats["whitespace"]) + len(padded_fields)
                    issue("空白", line, "首尾空白 " + ", ".join(padded_fields))

                board, layer = data["board"], data["layer"]
                view, mode = data["view"], data["mode"]
                if not board or not layer or not view or not mode:
                    continue

                bad_key = []
                if view not in VIEWS:
                    bad_key.append(f"view={view}")
                if mode not in MODES:
                    bad_key.append(f"mode={mode}")
                if bad_key:
                    stats["bad"] = int(stats["bad"]) + 1
                    issue("格式", line, "非法取值 " + ", ".join(bad_key))
                    continue

                key = (board, layer, view, mode)
                if key in seen_keys:
                    stats["dup"] = int(stats["dup"]) + 1
                    issue("重复行", line, f"{key_text(key)}，首次出现在第 {seen_keys[key]} 行")
                    continue
                seen_keys[key] = line

                values: dict[str, float] = {}
                bad_numbers = []
                for field in METRICS:
                    text = data[field]
                    if not text:
                        continue
                    try:
                        value = float(text)
                    except ValueError:
                        bad_numbers.append(f"{field}={text}")
                        continue
                    if not math.isfinite(value):
                        bad_numbers.append(f"{field}={text}")
                        continue
                    values[field] = value
                if bad_numbers:
                    stats["bad"] = int(stats["bad"]) + 1
                    issue("格式", line, "非法数值 " + ", ".join(bad_numbers))

                records.append({
                    "file": file_index, "line": line, "key": key, "values": values,
                })

        stats["unique"] = len(records)
        stats["ok"] = True
        return stats, records
    except (OSError, UnicodeError, csv.Error) as exc:
        del issues[issue_start:]
        issue("读取/表头", None, f"读取失败 {exc}")
        return new_stats(path), []


def file_label(stats_list: list[dict[str, object]], file_index: int) -> str:
    path = str(stats_list[file_index]["path"])
    suffix = f" #{file_index + 1}" if sum(
        item["path"] == path for item in stats_list
    ) > 1 else ""
    return md_code(path + suffix)


def summarize(paths: list[str]) -> tuple[str, bool]:
    stats_list: list[dict[str, object]] = []
    records: list[dict[str, object]] = []
    issues: list[tuple[str, int | None, int | None, str]] = []
    for index, path in enumerate(paths):
        stats, local = parse_file(path, index, issues)
        stats_list.append(stats)
        records.extend(local)

    pairs = list(dict.fromkeys(
        (str(record["key"][0]), str(record["key"][1])) for record in records
    ))
    if len(pairs) != EXPECTED_PAIRS:
        issues.append((
            "分组", None, None, f"板/层分组为 {len(pairs)}，期望 {EXPECTED_PAIRS}",
        ))

    expected_keys = [
        (board, layer, view, mode)
        for board, layer in pairs for view in VIEWS for mode in MODES
    ]
    keys_by_file: dict[int, set[tuple[str, str, str, str]]] = defaultdict(set)
    for record in records:
        keys_by_file[int(record["file"])].add(record["key"])

    for index, stats in enumerate(stats_list):
        if not stats["ok"]:
            continue
        missing = [key for key in expected_keys if key not in keys_by_file[index]]
        stats["missing"] = len(missing)
        issues.extend(("缺行", index, None, key_text(key)) for key in missing)

    pixel_groups: dict[tuple[int, str, str, str], dict[str, dict[str, object]]] = {}
    for record in records:
        file_index = int(record["file"])
        key = record["key"]
        values = record["values"]
        changed = values.get("changed_pixels")
        mask = values.get("mask_diff")
        if (changed is not None and changed != 0) or (mask is not None and mask != 0):
            stats_list[file_index]["pixel"] = int(stats_list[file_index]["pixel"]) + 1
            parts = [
                f"{field}={fmt(values[field])}"
                for field in ("changed_pixels", "mask_diff") if field in values
            ]
            issues.append((
                "像素差异", file_index, int(record["line"]),
                f"{key_text(key)}，{', '.join(parts)}",
            ))
        pixel_groups.setdefault(
            (file_index, key[0], key[1], key[2]), {}
        )[key[3]] = record

    for (file_index, board, layer, view), modes in pixel_groups.items():
        blocks = modes.get("blocks")
        adaptive = modes.get("adaptive")
        if blocks is None or adaptive is None:
            continue
        filled_blocks = blocks["values"].get("filled")
        filled_adaptive = adaptive["values"].get("filled")
        if filled_blocks is None or filled_adaptive is None:
            continue
        if not math.isclose(filled_blocks, filled_adaptive, rel_tol=0, abs_tol=1e-9):
            stats_list[file_index]["pixel"] = int(stats_list[file_index]["pixel"]) + 1
            issues.append((
                "像素差异", file_index, None,
                f"{board} / {layer} / {view}，filled "
                f"blocks={fmt(filled_blocks)} adaptive={fmt(filled_adaptive)}",
            ))

    samples: dict[tuple[str, str, str, str], dict[str, list[float]]] = defaultdict(
        lambda: defaultdict(list)
    )
    counts: Counter[tuple[str, str, str, str]] = Counter()
    for record in records:
        key = record["key"]
        counts[key] += 1
        for field, value in record["values"].items():
            samples[key][field].append(value)
    medians = {
        key: {
            field: statistics.median(values[field]) if values.get(field) else None
            for field in METRICS
        }
        for key, values in samples.items()
    }

    expected_set = set(expected_keys)
    display_keys = expected_keys + [key for key in samples if key not in expected_set]
    lines = [
        "# 自适应渲染性能汇总",
        "",
        f"输入 {len(paths)} 份 CSV，每份期望 {EXPECTED_ROWS} 条记录"
        f"（{EXPECTED_PAIRS} 个板/层 × {len(VIEWS)} 个视图 × {len(MODES)} 个模式）。",
        "",
        "## 数据检查",
        "",
    ]

    read_failures = sum(not stats["ok"] for stats in stats_list)
    missing_total = sum(int(stats["missing"]) for stats in stats_list)
    dup_total = sum(int(stats["dup"]) for stats in stats_list)
    blank_lines = sum(int(stats["blank_lines"]) for stats in stats_list)
    blank_fields = sum(int(stats["blank_fields"]) for stats in stats_list)
    whitespace = sum(int(stats["whitespace"]) for stats in stats_list)
    bad_total = sum(int(stats["bad"]) for stats in stats_list)
    pixel_total = sum(int(stats["pixel"]) for stats in stats_list)

    if blank_lines + blank_fields + whitespace == 0:
        blank_result = "无"
    else:
        blank_result = (
            f"空行 {blank_lines}，空字段 {blank_fields}，首尾空白 {whitespace}"
        )
    pixel_result = (
        "无（未发现非零 changed_pixels 或 mask_diff，filled 成对一致）"
        if pixel_total == 0 else f"{pixel_total} 项（见问题明细）"
    )
    summary_rows = [
        ["输入文件", str(len(paths))],
        ["有效唯一记录", f"{len(records)} / {EXPECTED_ROWS * len(paths)}"],
        ["板/层分组", f"{len(pairs)} / {EXPECTED_PAIRS}"
         + ("" if len(pairs) == EXPECTED_PAIRS else "（异常）")],
        ["缺行", "无" if missing_total == 0 else f"{missing_total} 条"],
        ["重复行", "无" if dup_total == 0 else f"{dup_total} 条"],
        ["空白", blank_result],
        ["格式/数值", "无" if bad_total == 0 else f"{bad_total} 项"],
        ["读取/表头", "无" if read_failures == 0 else f"{read_failures} 个文件"],
        ["像素差异", pixel_result],
    ]
    lines.extend(table(["检查项", "结果"], summary_rows))
    lines.extend(["", "### 文件明细", ""])

    file_rows = []
    for index, stats in enumerate(stats_list):
        blank_count = int(stats["blank_lines"]) + int(stats["blank_fields"]) + int(
            stats["whitespace"]
        )
        problems = (
            int(stats["missing"]) + int(stats["dup"]) + blank_count
            + int(stats["bad"]) + int(stats["pixel"])
        )
        status = "失败" if not stats["ok"] else (
            f"异常 {problems} 项" if problems else "正常"
        )
        file_rows.append([
            file_label(stats_list, index), str(stats["rows"]), str(stats["unique"]),
            str(stats["missing"]), str(stats["dup"]), str(blank_count),
            str(stats["bad"]), str(stats["pixel"]), status,
        ])
    lines.extend(table(
        ["文件", "数据行", "唯一键", "缺行", "重复行", "空白", "格式/数值", "像素差异", "状态"],
        file_rows, right_from=1,
    ))

    if issues:
        lines.extend(["", "### 问题明细", ""])
        issue_rows = [[
            md_cell(kind),
            "—" if file_index is None else file_label(stats_list, file_index),
            "—" if line is None else str(line),
            md_cell(detail),
        ] for kind, file_index, line, detail in issues]
        lines.extend(table(["类别", "文件", "行", "详情"], issue_rows, right_from=2))

    if not records:
        lines.extend(["", "没有可汇总的有效记录。"])
        return "\n".join(lines) + "\n", False

    lines.extend([
        "", "## 按板/层/视图/模式中位数", "",
        "按 `(board, layer, view, mode)` 跨输入文件取中位数，`n` 表示该键覆盖的文件数。"
        "`scale`、`x`、`y` 为相机参数，其余为性能指标。", "",
        "### 相机与耗时", "",
    ])

    def median_rows(fields: tuple[str, ...]) -> list[list[str]]:
        rows = []
        for key in display_keys:
            values = medians.get(key, {})
            rows.append([
                md_cell(key[0]), md_cell(key[1]), md_cell(key[2]), md_cell(key[3]),
                str(counts.get(key, 0)),
                *(fmt(values.get(field)) for field in fields),
            ])
        return rows

    lines.extend(table(
        ["板", "层", "视图", "模式", "n", *CAMERA, *TIMING],
        median_rows(CAMERA + TIMING), right_from=4,
    ))
    lines.extend(["", "### 负载与像素", ""])
    lines.extend(table(
        ["板", "层", "视图", "模式", "n", *WORK, *PIXEL],
        median_rows(WORK + PIXEL), right_from=4,
    ))

    def mean_over(keys: list[tuple[str, str, str, str]], field: str) -> float | None:
        values = [
            medians[key][field] for key in keys
            if key in medians and medians[key][field] is not None
        ]
        return statistics.fmean(values) if values else None

    def coverage(
        blocks: list[tuple[str, str, str, str]],
        adaptive: list[tuple[str, str, str, str]],
    ) -> str:
        covered = sum(
            1 for left, right in zip(blocks, adaptive)
            if left in medians and right in medians
        )
        return f"{covered}/{len(blocks)}"

    lines.extend([
        "", "## 均值对比", "",
        "先取每个 `(board, layer, view, mode)` 的多轮中位数，再等权求均值。"
        "单元格为 `blocks → adaptive`，`覆盖` 表示同时含有两种模式的组数。", "",
        "### 各层均值", "",
        "每个板/层在 `full`、`arc`、`mirror` 三个视图间等权。", "",
    ])

    layer_timing, layer_work = [], []
    work_fields = WORK + PIXEL
    for board, layer in pairs:
        blocks = [(board, layer, view, "blocks") for view in VIEWS]
        adaptive = [(board, layer, view, "adaptive") for view in VIEWS]
        covered = coverage(blocks, adaptive)
        layer_timing.append([
            md_cell(board), md_cell(layer), covered,
            *(arrow(mean_over(blocks, field), mean_over(adaptive, field))
              for field in TIMING),
        ])
        layer_work.append([
            md_cell(board), md_cell(layer), covered,
            *(arrow(mean_over(blocks, field), mean_over(adaptive, field))
              for field in work_fields),
        ])
    lines.extend(table(["板", "层", "覆盖", *TIMING], layer_timing, right_from=2))
    lines.extend(["", "#### 负载与像素", ""])
    lines.extend(table(["板", "层", "覆盖", *work_fields], layer_work, right_from=2))

    lines.extend([
        "", "### 各视图均值", "",
        "每个视图在全部板/层间等权，每块板/层权重相同。", "",
    ])
    view_timing, view_work = [], []
    for view in VIEWS:
        blocks = [(board, layer, view, "blocks") for board, layer in pairs]
        adaptive = [(board, layer, view, "adaptive") for board, layer in pairs]
        covered = coverage(blocks, adaptive)
        view_timing.append([
            md_cell(view), covered,
            *(arrow(mean_over(blocks, field), mean_over(adaptive, field))
              for field in TIMING),
        ])
        view_work.append([
            md_cell(view), covered,
            *(arrow(mean_over(blocks, field), mean_over(adaptive, field))
              for field in work_fields),
        ])
    lines.extend(table(["视图", "覆盖", *TIMING], view_timing, right_from=1))
    lines.extend(["", "#### 负载与像素", ""])
    lines.extend(table(["视图", "覆盖", *work_fields], view_work, right_from=1))

    return "\n".join(lines) + "\n", read_failures == 0


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(
        description="汇总多份 frames.csv 的自适应渲染性能中位数与均值对比。"
    )
    parser.add_argument(
        "csv_files", nargs="+", metavar="frames.csv",
        help="一份或多份 frames.csv 路径",
    )
    args = parser.parse_args(argv)
    report, success = summarize(args.csv_files)
    sys.stdout.write(report)
    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
