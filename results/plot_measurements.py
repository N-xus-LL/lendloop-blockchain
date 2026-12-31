#!/usr/bin/env python3
"""Plot cached LoopChain benchmark measurements.

Run ``python3 results/plot_measurements.py`` from any directory to plot all
completed CSV caches in ``measurements-cache/``. A cache file or directory can
be passed explicitly, and plots are written to ``results/graphs/`` by default.
Requires matplotlib (``python3 -m pip install matplotlib``).
"""

from __future__ import annotations

import argparse
import csv
import colorsys
import math
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

import matplotlib
from matplotlib.axes import Axes
from matplotlib.collections import LineCollection, PolyCollection
from matplotlib.ticker import MultipleLocator

matplotlib.use("Agg")
import matplotlib.pyplot as plt


PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_CACHE_DIR = PROJECT_ROOT / "measurements-cache"
DEFAULT_OUTPUT_DIR = PROJECT_ROOT / "results" / "graphs"
CSV_COLUMNS = {
    "scenario",
    "trial",
    "strategy",
    "runtime_us",
    "energy_j",
}
STRATEGY_ORDER = ("sequential", "threads", "mpi-1", "mpi-2", "mpi-4", "mpi-6")
STRATEGY_LABELS = {
    "sequential": "Sequential",
    "threads": "Threads",
    "mpi-1": "MPI-1",
    "mpi-2": "MPI-2",
    "mpi-4": "MPI-4",
    "mpi-6": "MPI-6",
}
SCENARIO_LABELS = {"fixed": "Fixed", "adaptive": "Adaptive"}
SCENARIO_HUES = {"fixed": 0.56, "adaptive": 0.0}
MODE_HUE_STEP = 30.0 / 360.0


@dataclass(frozen=True)
class Measurement:
    scenario: str
    trial: int
    strategy: str
    runtime_us: int
    energy_j: float | None


def interpolated_quantile(values: Iterable[float], probability: float) -> float:
    ordered = sorted(values)
    if not ordered:
        raise ValueError("Cannot calculate statistics for an empty sample set")
    position = probability * (len(ordered) - 1)
    lower = math.floor(position)
    upper = math.ceil(position)
    fraction = position - lower
    return ordered[lower] + (ordered[upper] - ordered[lower]) * fraction


def median(values: Iterable[float]) -> float:
    return interpolated_quantile(values, 0.5)


def load_cache(cache_path: Path) -> list[Measurement]:
    try:
        cache_file = cache_path.open("r", encoding="utf-8-sig", newline="")
    except OSError as error:
        raise ValueError(f"cannot open {cache_path}: {error}") from error

    with cache_file:
        data_lines = (line for line in cache_file if not line.startswith("#"))
        reader = csv.DictReader(data_lines)
        if reader.fieldnames is None:
            raise ValueError(f"{cache_path}: CSV header is missing")
        missing_columns = CSV_COLUMNS.difference(reader.fieldnames)
        if missing_columns:
            raise ValueError(
                f"{cache_path}: missing CSV columns: {', '.join(sorted(missing_columns))}"
            )

        records: list[Measurement] = []
        seen: set[tuple[str, int, str]] = set()
        for line_number, row in enumerate(reader, start=1):
            if not row or all(value is None or not value.strip() for value in row.values()):
                continue
            try:
                scenario = row["scenario"].strip()
                trial = int(row["trial"])
                strategy = row["strategy"].strip().lower()
                runtime_us = int(row["runtime_us"])
                energy_text = (row["energy_j"] or "").strip()
                energy_j = None if not energy_text or energy_text == "[MISSING]" else float(energy_text)
            except (AttributeError, TypeError, ValueError) as error:
                raise ValueError(f"{cache_path}: invalid row {line_number}: {error}") from error

            if scenario not in SCENARIO_LABELS:
                raise ValueError(f"{cache_path}: invalid scenario {scenario!r} in row {line_number}")
            if trial <= 0 or runtime_us <= 0:
                raise ValueError(f"{cache_path}: trial and runtime must be positive in row {line_number}")
            if energy_j is not None and (not math.isfinite(energy_j) or energy_j < 0):
                raise ValueError(f"{cache_path}: invalid energy value in row {line_number}")

            key = (scenario, trial, strategy)
            if key in seen:
                raise ValueError(f"{cache_path}: duplicate measurement for {key}")
            seen.add(key)
            records.append(Measurement(scenario, trial, strategy, runtime_us, energy_j))

    if not records:
        raise ValueError(f"{cache_path}: no measurement rows found")
    return records


def strategy_sort_key(strategy: str) -> tuple[int, str]:
    try:
        return STRATEGY_ORDER.index(strategy), strategy
    except ValueError:
        return len(STRATEGY_ORDER), strategy


def strategy_label(strategy: str) -> str:
    return STRATEGY_LABELS.get(strategy, strategy.title())


def filename_strategy(strategy: str) -> str:
    return "".join(character if character.isalnum() else "_" for character in strategy)


def strategy_color(scenario: str, strategy: str) -> tuple[float, float, float]:
    mode_index = strategy_sort_key(strategy)[0]
    hue = (SCENARIO_HUES[scenario] + mode_index * MODE_HUE_STEP) % 1.0
    return colorsys.hsv_to_rgb(hue, 0.76, 0.78)


def add_gradient_line(
    axis: Axes,
    x_values: list[int],
    y_values: list[float],
    colors: list[tuple[float, float, float]],
    linewidth: float,
    alpha: float,
) -> LineCollection:
    subdivisions = 32
    segments = []
    segment_colors = []
    for index in range(len(x_values) - 1):
        if not math.isfinite(y_values[index]) or not math.isfinite(y_values[index + 1]):
            continue
        start_x, end_x = x_values[index], x_values[index + 1]
        start_y, end_y = y_values[index], y_values[index + 1]
        start_color, end_color = colors[index], colors[index + 1]
        for step in range(subdivisions):
            start_fraction = step / subdivisions
            end_fraction = (step + 1) / subdivisions
            segments.append(
                [
                    (start_x + (end_x - start_x) * start_fraction,
                     start_y + (end_y - start_y) * start_fraction),
                    (start_x + (end_x - start_x) * end_fraction,
                     start_y + (end_y - start_y) * end_fraction),
                ]
            )
            color_fraction = (step + 0.5) / subdivisions
            segment_colors.append(
                tuple(
                    start_color[channel] + (end_color[channel] - start_color[channel]) * color_fraction
                    for channel in range(3)
                )
            )

    collection = LineCollection(
        segments,
        colors=segment_colors,
        linewidths=linewidth,
        alpha=alpha,
        zorder=2,
    )
    axis.add_collection(collection)
    return collection


def add_gradient_fill(
    axis: Axes,
    x_values: list[int],
    lower_values: list[float],
    upper_values: list[float],
    colors: list[tuple[float, float, float]],
    alpha: float = 0.2,
) -> PolyCollection:
    subdivisions = 32
    polygons = []
    fill_colors = []
    for index in range(len(x_values) - 1):
        if not all(
            math.isfinite(values[position])
            for values in (lower_values, upper_values)
            for position in (index, index + 1)
        ):
            continue

        start_x, end_x = x_values[index], x_values[index + 1]
        start_color, end_color = colors[index], colors[index + 1]
        for step in range(subdivisions):
            start_fraction = step / subdivisions
            end_fraction = (step + 1) / subdivisions
            start_lower = lower_values[index] + (lower_values[index + 1] - lower_values[index]) * start_fraction
            end_lower = lower_values[index] + (lower_values[index + 1] - lower_values[index]) * end_fraction
            start_upper = upper_values[index] + (upper_values[index + 1] - upper_values[index]) * start_fraction
            end_upper = upper_values[index] + (upper_values[index + 1] - upper_values[index]) * end_fraction
            start_segment_x = start_x + (end_x - start_x) * start_fraction
            end_segment_x = start_x + (end_x - start_x) * end_fraction
            polygons.append(
                [
                    (start_segment_x, start_lower),
                    (end_segment_x, end_lower),
                    (end_segment_x, end_upper),
                    (start_segment_x, start_upper),
                ]
            )
            color_fraction = (step + 0.5) / subdivisions
            fill_colors.append(
                tuple(
                    start_color[channel] + (end_color[channel] - start_color[channel]) * color_fraction
                    for channel in range(3)
                )
            )

    collection = PolyCollection(
        polygons,
        facecolors=fill_colors,
        edgecolors="none",
        alpha=alpha,
        zorder=0.5,
    )
    axis.add_collection(collection)
    return collection


def paired_values(
    records: list[Measurement],
    scenario: str,
    baseline: str,
    comparison: str,
) -> tuple[list[int], list[float], list[int], list[float]]:
    by_strategy: dict[str, dict[int, Measurement]] = {baseline: {}, comparison: {}}
    for record in records:
        if record.scenario == scenario and record.strategy in by_strategy:
            by_strategy[record.strategy][record.trial] = record

    trials: list[int] = []
    speedups: list[float] = []
    energy_trials: list[int] = []
    energy_changes: list[float] = []
    for trial in sorted(by_strategy[baseline].keys() & by_strategy[comparison].keys()):
        base = by_strategy[baseline][trial]
        compared = by_strategy[comparison][trial]
        trials.append(trial)
        speedups.append(base.runtime_us / compared.runtime_us)
        if base.energy_j is not None and compared.energy_j is not None and base.energy_j > 0:
            energy_trials.append(trial)
            energy_changes.append((compared.energy_j / base.energy_j - 1.0) * 100.0)
    return trials, speedups, energy_trials, energy_changes


def paired_series(
    records: list[Measurement],
    scenarios: tuple[str, ...],
    baseline: str,
    comparisons: tuple[str, ...],
    metric: str,
) -> list[tuple[str, str, str, list[int], list[float]]]:
    series = []
    compared_strategies = (baseline, *comparisons)
    for scenario in scenarios:
        for comparison in compared_strategies:
            trials, speedups, energy_trials, energy_changes = paired_values(
                records, scenario, baseline, comparison
            )
            trials_for_metric, values = (
                (trials, speedups) if metric == "runtime" else (energy_trials, energy_changes)
            )
            if not values:
                continue
            label = strategy_label(comparison)
            if len(scenarios) > 1:
                label = f"{SCENARIO_LABELS[scenario]} {label}"
            series.append((label, scenario, comparison, trials_for_metric, values))
    return series


def save_multi_trial_plot(
    cache_name: str,
    scenarios: tuple[str, ...],
    baseline: str,
    comparisons: tuple[str, ...],
    series: list[tuple[str, str, str, list[int], list[float]]],
    metric: str,
    output_dir: Path,
) -> Path:
    figure, axis = plt.subplots(figsize=(11, 6))
    for label, scenario, comparison, trials, values in series:
        color = strategy_color(scenario, comparison)
        center = median(values)
        suffix = "×" if metric == "runtime" else "%"
        axis.plot(
            trials,
            values,
            marker="o",
            markersize=3.5,
            linewidth=1.3,
            color=color,
            label=f"{label} (median {center:.2f}{suffix})",
        )
        axis.axhline(center, color=color, linestyle=":", linewidth=2.2, alpha=0.8)

    if metric == "energy":
        axis.axhline(0, color="#555555", linewidth=0.8, alpha=0.7)
        axis.set_ylabel(f"Consumption Ratio vs {strategy_label(baseline)} (%)")
    else:
        axis.set_ylabel(f"Speedup vs {strategy_label(baseline)} (×)")
    axis.set_xlabel("Trial")
    trials = sorted({trial for _, _, _, series_trials, _ in series for trial in series_trials})
    axis.set_xticks(trials)
    reference_values = [
        value
        for _, _, comparison, _, values in series
        if comparison == baseline
        for value in values
    ]
    reference_median = median(reference_values) if reference_values else 0.0
    label_offset = 0.0
    if metric == "energy":
        tick_interval = 5.0
        label_interval = 40.0
    elif baseline == "mpi-1" and "adaptive" in scenarios:
        tick_interval = 0.05
        label_interval = 0.5
        label_offset = round(reference_median % label_interval, 12)
        if math.isclose(label_offset, label_interval) or math.isclose(label_offset, 0.0):
            label_offset = 0.0
    elif baseline == "sequential" and scenarios == ("fixed",):
        tick_interval = 0.5
        label_interval = 2.0
        label_offset = 1.0
    else:
        tick_interval = 0.1 if baseline == "mpi-1" else 1.0
        label_interval = tick_interval * 2
    axis.yaxis.set_major_locator(
        MultipleLocator(label_interval, offset=label_offset)
    )
    axis.yaxis.set_minor_locator(MultipleLocator(tick_interval))
    axis.tick_params(axis="y", labelsize=8)
    axis.grid(which="major", alpha=0.25)
    axis.grid(which="minor", alpha=0.12)
    scenario_title = " & ".join(SCENARIO_LABELS[scenario] for scenario in scenarios)
    metric_title = "Runtime" if metric == "runtime" else "Energy"
    axis.set_title(f"{scenario_title} – {metric_title} (vs {strategy_label(baseline)})")
    axis.legend(ncol=2 if len(series) > 4 else 1, fontsize="small")
    figure.tight_layout()

    output_name = f"{cache_name}-vs_{filename_strategy(baseline)}-{metric}.png"
    if len(scenarios) == 1:
        output_name = f"{cache_name}-{scenarios[0]}-{output_name[len(cache_name) + 1:]}"
    output_path = output_dir / output_name
    figure.savefig(output_path, dpi=180)
    plt.close(figure)
    return output_path


def save_combined_summary_plot(
    cache_name: str,
    records: list[Measurement],
    metric: str,
    output_dir: Path,
    shade_iqr: bool = True,
) -> Path:
    strategies = [strategy for strategy in STRATEGY_ORDER if any(r.strategy == strategy for r in records)]
    positions = list(range(len(strategies)))
    figure, axis = plt.subplots(figsize=(10, 6))
    quantiles = ((0.25, "v"), (0.5, "o"), (0.75, "^"))
    has_values = False

    for scenario in SCENARIO_LABELS:
        scenario_records = [record for record in records if record.scenario == scenario]
        values_by_strategy: dict[str, list[float]] = {strategy: [] for strategy in strategies}
        for record in scenario_records:
            value = record.runtime_us / 1000.0 if metric == "runtime" else record.energy_j
            if value is not None:
                values_by_strategy[record.strategy].append(value)

        quantile_values = {
            probability: [
                interpolated_quantile(values_by_strategy[strategy], probability)
                if values_by_strategy[strategy]
                else math.nan
                for strategy in strategies
            ]
            for probability, _ in quantiles
        }
        if any(math.isfinite(value) for values in quantile_values.values() for value in values):
            has_values = True
        x_values = positions
        mode_colors = [strategy_color(scenario, strategy) for strategy in strategies]

        if shade_iqr:
            add_gradient_fill(
                axis,
                x_values,
                quantile_values[0.25],
                quantile_values[0.75],
                mode_colors,
                alpha=0.2,
            )

        for probability, marker in quantiles:
            y_values = quantile_values[probability]
            add_gradient_line(
                axis,
                x_values,
                y_values,
                mode_colors,
                linewidth=1.7 if probability == 0.5 else 1.0,
                alpha=0.9 if probability == 0.5 else 0.65,
            )
            for position, strategy, value in zip(x_values, strategies, y_values):
                if math.isfinite(value):
                    axis.scatter(
                        position,
                        value,
                        color=strategy_color(scenario, strategy),
                        marker=marker,
                        s=34,
                        zorder=4,
                    )

    if not has_values:
        axis.text(0.5, 0.5, "No energy readings available", ha="center", va="center", transform=axis.transAxes)
    label = "Runtime (ms)" if metric == "runtime" else "Energy (J)"
    axis.set_ylabel(label)
    axis.set_xticks(positions, [strategy_label(strategy) for strategy in strategies])
    axis.set_title(f"Fixed & Adaptive – Median {'Runtime' if metric == 'runtime' else 'Energy'}")
    if metric == "runtime":
        axis.yaxis.set_major_locator(MultipleLocator(2000.0))
        axis.grid(axis="y", which="major", alpha=0.25)
    else:
        axis.yaxis.set_major_locator(MultipleLocator(5.0))
        axis.grid(axis="y", which="major", alpha=0.25)
    figure.tight_layout()
    output_path = output_dir / f"{cache_name}-fixed-and-adaptive-median-{metric}.png"
    figure.savefig(output_path, dpi=180)
    plt.close(figure)
    return output_path


def plot_cache(cache_path: Path, output_dir: Path, shade_iqr: bool = True) -> list[Path]:
    records = load_cache(cache_path)
    output_dir.mkdir(parents=True, exist_ok=True)
    outputs: list[Path] = []
    cache_name = cache_path.stem

    for scenario in SCENARIO_LABELS:
        scenario_records = [record for record in records if record.scenario == scenario]
        if not scenario_records:
            continue
        strategies = {record.strategy for record in scenario_records}
        if "sequential" not in strategies:
            continue
        comparisons = tuple(
            strategy for strategy in STRATEGY_ORDER if strategy != "sequential" and strategy in strategies
        )
        mpi_comparisons = tuple(
            strategy for strategy in ("mpi-2", "mpi-4", "mpi-6") if strategy in strategies
        )
        comparison_sets = (
            ("sequential", comparisons),
            ("mpi-1", mpi_comparisons if "mpi-1" in strategies else ()),
        )
        for baseline, compared_strategies in comparison_sets:
            if baseline not in strategies or not compared_strategies:
                continue
            for metric in ("runtime", "energy"):
                series = paired_series(records, (scenario,), baseline, compared_strategies, metric)
                if series:
                    outputs.append(
                        save_multi_trial_plot(
                            cache_name,
                            (scenario,),
                            baseline,
                            compared_strategies,
                            series,
                            metric,
                            output_dir,
                        )
                    )

    if all(any(record.scenario == scenario for record in records) for scenario in SCENARIO_LABELS):
        for metric in ("runtime", "energy"):
            outputs.append(save_combined_summary_plot(cache_name, records, metric, output_dir, shade_iqr))
    return outputs


def cache_files(input_path: Path) -> list[Path]:
    if input_path.is_file():
        return [input_path]
    if not input_path.is_dir():
        raise ValueError(f"input path does not exist: {input_path}")
    return sorted(path for path in input_path.glob("*.csv") if not path.name.endswith(".staging.csv"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "cache",
        nargs="?",
        type=Path,
        default=DEFAULT_CACHE_DIR,
        help="cache CSV or directory of CSV files (default: %(default)s)",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=DEFAULT_OUTPUT_DIR,
        help="directory for generated PNG files (default: %(default)s)",
    )
    shade_group = parser.add_mutually_exclusive_group()
    shade_group.add_argument(
        "--shade-iqr",
        dest="shade_iqr",
        action="store_true",
        help="shade the interquartile range on combined Fixed/Adaptive summary plots (default)",
    )
    shade_group.add_argument(
        "--no-shade-iqr",
        dest="shade_iqr",
        action="store_false",
        help="disable the IQR gradient on combined Fixed/Adaptive summary plots",
    )
    parser.set_defaults(shade_iqr=True)
    arguments = parser.parse_args(argv)

    try:
        files = cache_files(arguments.cache)
        if not files:
            raise ValueError(f"no cache CSV files found in {arguments.cache}")
        for cache_path in files:
            outputs = plot_cache(cache_path, arguments.output_dir, arguments.shade_iqr)
            print(f"{cache_path}: wrote {len(outputs)} graph(s) to {arguments.output_dir}")
            for output in outputs:
                print(f"  {output.name}")
    except (OSError, ValueError, csv.Error) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())