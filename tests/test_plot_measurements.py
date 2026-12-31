import contextlib
import colorsys
import csv
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "results"))

import plot_measurements


class PlotMeasurementsTests(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary_directory.name)
        self.cache_path = self.directory / "sample-cache.csv"
        with self.cache_path.open("w", encoding="utf-8", newline="") as cache_file:
            cache_file.write("# manifest_sha256=example\n# cache metadata\n")
            writer = csv.writer(cache_file)
            writer.writerow(
                [
                    "scenario",
                    "trial",
                    "strategy",
                    "mpi_ranks",
                    "order_position",
                    "energy_participants",
                    "runtime_us",
                    "energy_j",
                    "actual_difficulties",
                ]
            )
            writer.writerows(
                [
                    ["fixed", 1, "sequential", 0, 1, 1, 1000, 10.0, "5;5"],
                    ["fixed", 1, "threads", 0, 2, 1, 500, 8.0, "5;5"],
                    ["fixed", 2, "sequential", 0, 1, 1, 2000, 20.0, "5;5"],
                    ["fixed", 2, "threads", 0, 2, 1, 1000, "[MISSING]", "5;5"],
                ]
            )

    def tearDown(self):
        self.temporary_directory.cleanup()

    def test_interpolated_quantiles_match_measurement_statistics(self):
        self.assertEqual(plot_measurements.median([1, 2, 3, 4]), 2.5)
        self.assertEqual(plot_measurements.interpolated_quantile([1, 2, 3, 4], 0.25), 1.75)
        self.assertEqual(plot_measurements.interpolated_quantile([1, 2, 3, 4], 0.75), 3.25)

    def test_gradient_line_transitions_between_mode_colors(self):
        figure, axis = plot_measurements.plt.subplots()
        collection = plot_measurements.add_gradient_line(
            axis, [0, 1], [1.0, 2.0], [(1.0, 0.0, 0.0), (0.0, 0.0, 1.0)], 1.0, 1.0
        )

        self.assertEqual(len(collection.get_segments()), 32)
        self.assertAlmostEqual(collection.get_segments()[0][0][0], 0.0)
        self.assertAlmostEqual(collection.get_segments()[-1][-1][0], 1.0)
        colors = collection.get_colors()
        self.assertGreater(colors[0][0], colors[0][2])
        self.assertGreater(colors[-1][2], colors[-1][0])
        plot_measurements.plt.close(figure)

    def test_gradient_iqr_fill_transitions_between_mode_colors_with_requested_alpha(self):
        figure, axis = plot_measurements.plt.subplots()
        collection = plot_measurements.add_gradient_fill(
            axis,
            [0, 1],
            [1.0, 2.0],
            [3.0, 4.0],
            [(1.0, 0.0, 0.0), (0.0, 0.0, 1.0)],
            alpha=0.2,
        )

        self.assertEqual(len(collection.get_paths()), 32)
        self.assertAlmostEqual(collection.get_alpha(), 0.2)
        colors = collection.get_facecolors()
        self.assertGreater(colors[0][0], colors[0][2])
        self.assertGreater(colors[-1][2], colors[-1][0])
        plot_measurements.plt.close(figure)

    def test_combined_summary_aligns_points_and_shades_iqr_by_default(self):
        records = [
            plot_measurements.Measurement(scenario, trial, strategy, 1000 * trial * (index + 1),
                                          float(trial * (index + 1)))
            for scenario in ("fixed", "adaptive")
            for trial in (1, 2)
            for index, strategy in enumerate(plot_measurements.STRATEGY_ORDER)
        ]
        output_directory = self.directory / "combined-summary"
        output_directory.mkdir()
        plotted_x = []
        plotted_ticks = []
        fill_calls = []
        original_scatter = plot_measurements.plt.Axes.scatter
        original_set_xticks = plot_measurements.plt.Axes.set_xticks
        original_add_gradient_fill = plot_measurements.add_gradient_fill

        def capture_scatter(axis, x, y, *args, **kwargs):
            plotted_x.append(x)
            return original_scatter(axis, x, y, *args, **kwargs)

        def capture_xticks(axis, ticks, *args, **kwargs):
            plotted_ticks.extend(ticks)
            return original_set_xticks(axis, ticks, *args, **kwargs)

        def capture_gradient_fill(axis, *args, **kwargs):
            fill_calls.append((args, kwargs))
            return original_add_gradient_fill(axis, *args, **kwargs)

        def unexpected_legend(*args, **kwargs):
            raise AssertionError("combined summary plots should not have a legend")

        with patch.object(plot_measurements.plt.Axes, "scatter", new=capture_scatter), \
                patch.object(plot_measurements.plt.Axes, "set_xticks", new=capture_xticks), \
                patch.object(plot_measurements, "add_gradient_fill", new=capture_gradient_fill), \
                patch.object(plot_measurements.plt.Axes, "legend", new=unexpected_legend):
            output = plot_measurements.save_combined_summary_plot(
                "sample", records, "runtime", output_directory
            )

        expected_positions = list(range(len(plot_measurements.STRATEGY_ORDER)))
        self.assertEqual(set(plotted_x), set(expected_positions))
        self.assertEqual(plotted_ticks, expected_positions)
        self.assertEqual(len(fill_calls), 2)
        self.assertTrue(all(kwargs["alpha"] == 0.2 for _, kwargs in fill_calls))
        self.assertTrue(output.is_file())

        fill_calls.clear()
        with patch.object(plot_measurements, "add_gradient_fill", new=capture_gradient_fill), \
                patch.object(plot_measurements.plt.Axes, "legend", new=unexpected_legend):
            plot_measurements.save_combined_summary_plot(
                "sample", records, "runtime", output_directory, shade_iqr=False
            )

        self.assertEqual(fill_calls, [])

    def test_iqr_cli_options_are_forwarded_to_plotter(self):
        with patch.object(plot_measurements, "cache_files", return_value=[self.cache_path]), \
                patch.object(plot_measurements, "plot_cache", return_value=[]) as plot_cache, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(plot_measurements.main([str(self.cache_path)]), 0)

        plot_cache.assert_called_once_with(
            self.cache_path, plot_measurements.DEFAULT_OUTPUT_DIR, True
        )

        with patch.object(plot_measurements, "cache_files", return_value=[self.cache_path]), \
                patch.object(plot_measurements, "plot_cache", return_value=[]) as plot_cache, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(
                plot_measurements.main([str(self.cache_path), "--no-shade-iqr"]), 0
            )

        plot_cache.assert_called_once_with(
            self.cache_path, plot_measurements.DEFAULT_OUTPUT_DIR, False
        )

    def test_multi_trial_plots_emphasize_medians_and_use_smaller_y_ticks(self):
        series = [
            ("Sequential", "fixed", "sequential", [1, 2], [1.0, 1.0]),
            ("Threads", "fixed", "threads", [1, 2], [2.0, 3.0]),
        ]
        median_line_widths = []
        tick_parameters = []
        original_axhline = plot_measurements.plt.Axes.axhline
        original_tick_params = plot_measurements.plt.Axes.tick_params

        def capture_axhline(axis, *args, **kwargs):
            median_line_widths.append(kwargs.get("linewidth"))
            return original_axhline(axis, *args, **kwargs)

        def capture_tick_params(axes_object, *args, **kwargs):
            tick_parameters.append(kwargs)
            return original_tick_params(axes_object, *args, **kwargs)

        with patch.object(plot_measurements.plt.Axes, "axhline", new=capture_axhline), \
                patch.object(plot_measurements.plt.Axes, "tick_params", new=capture_tick_params):
            output = plot_measurements.save_multi_trial_plot(
                "sample", ("fixed",), "sequential", ("threads",), series, "runtime", self.directory
            )

        self.assertEqual(median_line_widths, [2.2, 2.2])
        self.assertTrue(
            any(parameters.get("axis") == "y" and parameters.get("labelsize") == 8
                for parameters in tick_parameters)
        )
        self.assertEqual(output.name, "sample-fixed-vs_sequential-runtime.png")

    def test_trial_plot_uses_scenario_aware_y_tick_intervals(self):
        series = [
            ("MPI-1", "fixed", "mpi-1", [1, 2], [1.0, 1.0]),
            ("MPI-2", "fixed", "mpi-2", [1, 2], [0.8, 0.8]),
        ]
        intervals = []
        original_multiple_locator = plot_measurements.MultipleLocator

        def capture_multiple_locator(interval, offset=0.0):
            intervals.append((interval, offset))
            return original_multiple_locator(interval, offset=offset)

        with patch.object(plot_measurements, "MultipleLocator", new=capture_multiple_locator):
            plot_measurements.save_multi_trial_plot(
                "sample", ("adaptive",), "mpi-1", ("mpi-2",), series, "runtime", self.directory
            )
            plot_measurements.save_multi_trial_plot(
                "sample", ("fixed",), "mpi-1", ("mpi-2",), series, "runtime", self.directory
            )
            plot_measurements.save_multi_trial_plot(
                "sample", ("fixed",), "sequential", ("mpi-2",), series, "runtime", self.directory
            )
            plot_measurements.save_multi_trial_plot(
                "sample", ("fixed",), "mpi-1", ("mpi-2",), series, "energy", self.directory
            )
            plot_measurements.save_multi_trial_plot(
                "sample", ("adaptive",), "sequential", ("mpi-2",), series, "energy", self.directory
            )

        self.assertEqual(
            intervals,
            [
                (0.5, 0.0), (0.05, 0.0),
                (0.2, 0.0), (0.1, 0.0),
                (2.0, 1.0), (0.5, 0.0),
                (20.0, 0.0), (5.0, 0.0),
                (20.0, 0.0), (5.0, 0.0),
            ],
        )

    def test_combined_median_plots_use_requested_y_axis_steps(self):
        records = [
            plot_measurements.Measurement(scenario, trial, "sequential", trial * 1000, trial * 5.0)
            for scenario in ("fixed", "adaptive")
            for trial in (1, 2)
        ]
        intervals = []
        original_multiple_locator = plot_measurements.MultipleLocator

        def capture_multiple_locator(interval, offset=0.0):
            intervals.append((interval, offset))
            return original_multiple_locator(interval, offset=offset)

        with patch.object(plot_measurements, "MultipleLocator", new=capture_multiple_locator):
            plot_measurements.save_combined_summary_plot(
                "sample", records, "runtime", self.directory
            )
            plot_measurements.save_combined_summary_plot(
                "sample", records, "energy", self.directory
            )

        self.assertEqual(intervals, [(2000.0, 0.0), (5.0, 0.0)])

    def test_generates_sequential_comparison_graphs_without_single_scenario_summaries(self):
        records = plot_measurements.load_cache(self.cache_path)
        trials, speedups, energy_trials, energy_changes = plot_measurements.paired_values(
            records, "fixed", "sequential", "threads"
        )
        self.assertEqual(trials, [1, 2])
        self.assertEqual(speedups, [2.0, 2.0])
        self.assertEqual(energy_trials, [1])
        self.assertEqual(len(energy_changes), 1)
        self.assertAlmostEqual(energy_changes[0], -20.0)

        output_directory = self.directory / "graphs"
        outputs = plot_measurements.plot_cache(self.cache_path, output_directory)
        output_names = {output.name for output in outputs}
        self.assertEqual(len(outputs), 2)
        self.assertIn("sample-cache-fixed-vs_sequential-runtime.png", output_names)
        self.assertIn("sample-cache-fixed-vs_sequential-energy.png", output_names)
        self.assertFalse(any(name.endswith("-fixed-runtime.png") for name in output_names))
        self.assertFalse(any(name.endswith("-fixed-energy.png") for name in output_names))
        self.assertTrue(all(output.is_file() and output.stat().st_size > 0 for output in outputs))

    def test_generates_requested_median_and_reference_comparison_graphs(self):
        cache_path = self.directory / "combined-cache.csv"
        strategies = plot_measurements.STRATEGY_ORDER
        with cache_path.open("w", encoding="utf-8", newline="") as cache_file:
            cache_file.write("# manifest_sha256=example\n")
            writer = csv.writer(cache_file)
            writer.writerow(
                [
                    "scenario",
                    "trial",
                    "strategy",
                    "mpi_ranks",
                    "order_position",
                    "energy_participants",
                    "runtime_us",
                    "energy_j",
                    "actual_difficulties",
                ]
            )
            for scenario in ("fixed", "adaptive"):
                for trial in (1, 2):
                    for index, strategy in enumerate(strategies):
                        writer.writerow(
                            [scenario, trial, strategy, 0, index + 1, 1, (index + 1) * trial * 1000,
                             (index + 1) * trial * 2.0, "5;5"]
                        )

        records = plot_measurements.load_cache(cache_path)
        sequential_series = plot_measurements.paired_series(
            records, ("fixed", "adaptive"), "sequential", strategies[1:], "runtime"
        )
        self.assertEqual(len(sequential_series), 12)
        self.assertEqual(sequential_series[0][0], "Fixed Sequential")
        self.assertEqual(sequential_series[0][4], [1.0, 1.0])
        mpi_series = plot_measurements.paired_series(
            records, ("fixed", "adaptive"), "mpi-1", ("mpi-2", "mpi-4", "mpi-6"), "runtime"
        )
        self.assertEqual([item[0] for item in mpi_series], [
            "Fixed MPI-1", "Fixed MPI-2", "Fixed MPI-4", "Fixed MPI-6",
            "Adaptive MPI-1", "Adaptive MPI-2", "Adaptive MPI-4", "Adaptive MPI-6",
        ])
        self.assertEqual(mpi_series[0][4], [1.0, 1.0])
        self.assertEqual(mpi_series[1][4], [0.75, 0.75])
        self.assertEqual(mpi_series[2][4], [0.6, 0.6])
        self.assertEqual(mpi_series[3][4], [0.5, 0.5])
        self.assertAlmostEqual(plot_measurements.MODE_HUE_STEP, 24.0 / 360.0)
        self.assertAlmostEqual(
            colorsys.rgb_to_hsv(*plot_measurements.strategy_color("fixed", "mpi-1"))[0],
            (plot_measurements.SCENARIO_HUES["fixed"] + 2 * plot_measurements.MODE_HUE_STEP) % 1.0,
        )
        self.assertAlmostEqual(
            colorsys.rgb_to_hsv(*plot_measurements.strategy_color("fixed", "mpi-6"))[0],
            (plot_measurements.SCENARIO_HUES["fixed"] + 5 * plot_measurements.MODE_HUE_STEP) % 1.0,
        )
        self.assertNotEqual(
            plot_measurements.strategy_color("fixed", "threads"),
            plot_measurements.strategy_color("adaptive", "threads"),
        )

        outputs = plot_measurements.plot_cache(cache_path, self.directory / "combined-graphs")
        output_names = {output.name for output in outputs}
        self.assertEqual(output_names, {
            "combined-cache-fixed-and-adaptive-median-runtime.png",
            "combined-cache-fixed-and-adaptive-median-energy.png",
            "combined-cache-fixed-vs_sequential-runtime.png",
            "combined-cache-fixed-vs_sequential-energy.png",
            "combined-cache-adaptive-vs_sequential-runtime.png",
            "combined-cache-adaptive-vs_sequential-energy.png",
            "combined-cache-fixed-vs_mpi_1-runtime.png",
            "combined-cache-fixed-vs_mpi_1-energy.png",
            "combined-cache-adaptive-vs_mpi_1-runtime.png",
            "combined-cache-adaptive-vs_mpi_1-energy.png",
        })
        self.assertEqual(len(outputs), 10)
        self.assertTrue(all(output.is_file() and output.stat().st_size > 0 for output in outputs))


if __name__ == "__main__":
    unittest.main()