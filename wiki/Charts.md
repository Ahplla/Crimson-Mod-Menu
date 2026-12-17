# Charts

A chart shows a value over time on a settings page, such as frame time, ping, memory use or any other sampled measurement. SetItemChart attaches chart data to an existing LONG_TEXT row and PushChartSample streams samples into it. An older host reports the missing capability through a false return value. API version 1, the control type list and registration ABI remain unchanged.

## The placeholder row

Register the chart's row as an ordinary CRIMSON_CONTROL_LONG_TEXT item. Its title becomes the chart title. Its description is the fallback for an older host: a host without chart support shows the row as plain text, so write a useful textual summary there, such as Ping: 42 ms. LONG_TEXT suits this best because it is read only, never focusable, stores no value and needs no value callbacks.

When the host supports charts, it draws the chart in place of the description. Charts attached to any other control type are stored but not drawn. When the set call returns false because the host is older, keep the description current with UpdateItem at a modest rate instead.

## Independent plots in one row

Set CRIMSON_CHART_SPLIT_SERIES to give each of up to four series its own plot, label, latest value and automatic range. With both bounds automatic, each line or area panel adds padding around its visible samples and rounds its limits outward using steps of 1, 2 or 5 times a power of ten. For fixed point formats, the smallest step matches the displayed precision. Read the labels on each panel when comparing changes. Explicit bounds apply to every panel. The chart kind and number format are shared. Existing charts retain a shared plot by default. Keep using the same zero based series indices when pushing samples. The flag reads the same in every tier, so the snippet below shows it once; for the full three-tier set_item_chart call, see [configuring and replacing charts](#configuring--replacing-charts).

```cpp
bool SetPanels(crimson::Mod& mod, const CrimsonChartSeries (&series)[4]) {
    CrimsonChart chart{};
    chart.struct_size = sizeof(chart);
    chart.kind = CRIMSON_CHART_LINE;
    chart.flags = CRIMSON_CHART_SPLIT_SERIES;
    chart.height_rows = 4;
    chart.series = series;
    chart.series_count = 4;
    if (mod.SetItemChart("monitor", "usage", &chart)) return true;
    chart.flags = 0;
    return mod.SetItemChart("monitor", "usage", &chart);
}
```

## Configuring & replacing charts

SetItemChart copies the complete description and any initial values before returning, and supplies the mod identity itself. Pass a null chart to remove it. It returns true when accepted and false for invalid arguments, an unregistered mod or the CRIMSON_CHART_MAX_PER_MOD (256) limit. Calling it again replaces the configuration and sample history.

| CrimsonChart field | Meaning |
| --- | --- |
| struct_size | sizeof(CrimsonChart) |
| kind | CRIMSON_CHART_LINE, CRIMSON_CHART_AREA or CRIMSON_CHART_BARS |
| flags | CRIMSON_CHART_FIXED_Y_MIN, CRIMSON_CHART_FIXED_Y_MAX and CRIMSON_CHART_SPLIT_SERIES. Unset bounds scale to data |
| height_rows | Chart height in standard rows, 1 to CRIMSON_CHART_MAX_HEIGHT_ROWS (8); zero means 3 |
| y_min, y_max | Fixed bounds, used only with their flag; y_min below y_max when both are fixed |
| value_format | Empty, or one %f or %g conversion such as %.1f ms |
| series, series_count | 1 to CRIMSON_CHART_MAX_SERIES (4) CrimsonChartSeries entries |
| reserved | Set to zero |

| CrimsonChartSeries field | Meaning |
| --- | --- |
| label | UTF-8 legend label, up to 128 bytes; may be empty |
| values, value_count | Initial samples, oldest first; values may be null when value_count is zero |
| capacity | Ring buffer size, 1 to CRIMSON_CHART_MAX_POINTS (512); zero selects at least 120 |
| color | RGBA line color; zero alpha selects the menu palette automatically |
| reserved | Set to zero |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Attach a two-series line chart to a LONG_TEXT row with fixed Y lower bound.
void ConfigureFrameChart(crimson::App& app) {
    app.Tab("Stats", "Diagnostics")
       .Section("Perf", "Performance")
       .LongText("FrameTime", "Frame Time", "Fallback: CPU and GPU timings.")
       .Chart(
           CRIMSON_CHART_LINE,
           {
               { "CPU", {}, 120, {} },
               { "GPU", {}, 120, {} }
           },
           3,
           "%.1f ms",
           0.0f,
           100.0f,
           CRIMSON_CHART_FIXED_Y_MIN);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool ConfigureFrameChartLegacy(crimson::Mod& mod) {
    CrimsonChartSeries series[2]{};
    series[0].label = "CPU";
    series[1].label = "GPU";

    CrimsonChart chart{};
    chart.struct_size = sizeof(chart);
    chart.kind = CRIMSON_CHART_LINE;
    chart.flags = CRIMSON_CHART_FIXED_Y_MIN;
    chart.y_min = 0.0f;
    chart.value_format = "%.1f ms";
    chart.series = series;
    chart.series_count = 2;
    return mod.SetItemChart("Stats", "FrameTime", &chart);
}
```

#### C API

```c
void ConfigureFrameChartC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_item_chart)) return;
    CrimsonChartSeries series[2];
    memset(series, 0, sizeof(series));
    series[0].label = "CPU";
    series[1].label = "GPU";

    CrimsonChart chart;
    memset(&chart, 0, sizeof(chart));
    chart.struct_size = sizeof(chart);
    chart.kind = CRIMSON_CHART_LINE;
    chart.flags = CRIMSON_CHART_FIXED_Y_MIN;
    chart.y_min = 0.0f;
    chart.value_format = "%.1f ms";
    chart.series = series;
    chart.series_count = 2;
    api->set_item_chart("example_perf", "Stats", "FrameTime", &chart);
}
```

<!-- sdk-tabs:end -->

## Streaming samples

PushChartSample appends one sample to a series ring buffer. Once the buffer is full, each sample replaces the oldest. It returns false when no chart is set for the row or the series index is out of range. Samples may be submitted from any thread, including once per frame. NaN and infinite values are stored as visual gaps without affecting vertical scaling.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Push live frame metrics from a worker or render hook; NaN draws a gap.
void PushFrameMetrics(crimson::App& app, float cpu_ms, float gpu_ms) {
    app.PushChartSample("Stats", "FrameTime", 0, cpu_ms);
    app.PushChartSample("Stats", "FrameTime", 1, gpu_ms);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool PushFrameMetricsLegacy(crimson::Mod& mod, float cpu_ms, float gpu_ms) {
    return mod.PushChartSample("Stats", "FrameTime", 0, cpu_ms) &&
           mod.PushChartSample("Stats", "FrameTime", 1, gpu_ms);
}
```

#### C API

```c
void PushFrameMetricsC(const CrimsonModMenuApiV1* api, float cpu_ms, float gpu_ms) {
    if (!api || !CRIMSON_API_HAS(*api, push_chart_sample)) return;
    api->push_chart_sample("example_perf", "Stats", "FrameTime", 0, cpu_ms);
    api->push_chart_sample("example_perf", "Stats", "FrameTime", 1, gpu_ms);
}
```

<!-- sdk-tabs:end -->

## Appearance

A multi-row chart shows its title top left, current value top right in gold, per-series legend, right-edge range labels, and subtle grid rules. A one-row chart renders as a compact inline sparkline with no legend or axis labels. When no finite samples exist, the host shows the localized text for No data.
