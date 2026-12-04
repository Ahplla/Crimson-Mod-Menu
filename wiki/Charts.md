# Charts

A chart shows a value over time on a settings page, such as frame time, ping, memory use or any other sampled measurement. Mod::SetItemChart attaches chart data to an existing LONG_TEXT row and Mod::PushChartSample streams samples into it. An older host reports the missing capability through a false return value. API version 1, the control type list and registration ABI remain unchanged.

## The placeholder row

Register the chart's row as an ordinary CRIMSON_CONTROL_LONG_TEXT item. Its title becomes the chart title. Its description is the fallback for an older host: a host without chart support shows the row as plain text, so write a useful textual summary there, such as "Ping: 42 ms". LONG_TEXT suits this best because it is read only, never focusable, stores no value and needs no value callbacks.

When the host supports charts, it draws the chart in place of the description. Charts attached to any other control type are stored but not drawn. When the set call returns false because the host is older, keep the description current with UpdateItem at a modest rate instead.

## Setting a chart

SetItemChart(tab, item, chart) copies the complete description and any initial values before returning, and supplies the mod identity itself. Pass a null chart to remove it. It returns true when accepted and false for invalid arguments, an unregistered mod or the CRIMSON_CHART_MAX_PER_MOD (256) charts per mod limit. A rejected call keeps the previous chart. A chart can be set before or after its tab content is loaded, survives content refreshes and language changes, and is removed when the mod unregisters or replaces its registration.

| CrimsonChart field | Meaning |
| --- | --- |
| struct_size | sizeof(CrimsonChart) |
| kind | CRIMSON_CHART_LINE, CRIMSON_CHART_AREA or CRIMSON_CHART_BARS |
| flags | CRIMSON_CHART_FIXED_Y_MIN and CRIMSON_CHART_FIXED_Y_MAX; an unset bound scales to the data |
| height_rows | Chart height in standard rows, 1 to CRIMSON_CHART_MAX_HEIGHT_ROWS (8); zero means CRIMSON_CHART_DEFAULT_HEIGHT_ROWS (3) |
| y_min, y_max | Fixed bounds, used only with their flag; they must be finite, and y_min below y_max when both are fixed |
| value_format | Empty, or one %f or %g conversion with an optional single-digit precision, such as "%.1f ms"; "%%" prints a percent sign |
| series, series_count | 1 to CRIMSON_CHART_MAX_SERIES (4) CrimsonChartSeries entries |
| reserved | Set to zero |

| CrimsonChartSeries field | Meaning |
| --- | --- |
| label | UTF-8 legend label, up to 128 bytes; may be empty |
| values, value_count | Initial samples, oldest first; values may be null when value_count is zero |
| capacity | Ring buffer size, 1 to CRIMSON_CHART_MAX_POINTS (512); zero means the larger of CRIMSON_CHART_DEFAULT_POINTS (120) and value_count, at most CRIMSON_CHART_MAX_POINTS |
| color | RGBA line color; zero alpha selects the menu palette, using game gold, trade blue, unique item orange and management green |
| reserved | Set to zero |

When more initial values than capacity are given, the newest ones are kept. Calling the function again replaces the configuration and sample history. Publish new samples through PushChartSample to preserve existing history.

## Streaming samples

PushChartSample(tab, item, series, value) appends one sample. Once the buffer is full, each sample replaces the oldest. It returns false when no chart is set for the row or the series index is out of range. Samples may be submitted from any thread, including once per frame. The menu presents new samples when the row is visible. Coordinate calls with replacement and removal of the chart.

NaN and infinite values are stored as gaps. A line or area breaks at a gap, a bar is omitted, and gaps never affect scaling.

## Appearance

The chart is an extension control using game colors and the row's native background, the title at the top left and the current value at the top right in gold. With more than one series, a separate legend below the title shows each series' color, label and current value. Long labels clip inside their columns. The maximum and minimum of the vertical range are labeled at the right, and subtle grid lines divide the plot into thirds, with a slightly brighter bottom axis and zero line. The newest sample sits at the right edge, so a partly filled buffer grows in from the right.

A one-row chart is a compact sparkline: the title on the left, the plot in the control column and the current value at the right, without range labels or legend. Automatic bounds add a small margin. A constant series is drawn as a flat line through the middle. Bar charts include zero unless a bound is fixed. A chart without finite samples shows the localized text "No data". All sizes follow the menu's normal screen scaling.

## Example

```cpp
#include "crimson_mod_menu.hpp"

class FrameChart {
public:
    explicit FrameChart(const crimson::Client& client)
        : client_(client), mod_(client, "example_perf") {}

    bool Connect() {
        if (!client_) return false;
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
        // An older host without chart support reports false, so the row keeps its text.
        return mod_.SetItemChart("stats", "frame_time", &chart);
    }

    bool Sample(float cpuMs, float gpuMs) const {
        const bool cpuOk = mod_.PushChartSample("stats", "frame_time", 0, cpuMs);
        const bool gpuOk = mod_.PushChartSample("stats", "frame_time", 1, gpuMs);
        return cpuOk && gpuOk;
    }

private:
    const crimson::Client& client_;
    crimson::Mod mod_;
};
```

Connect the client and register example_perf before constructing the helper with that client and calling Connect. Publish frame_time as LONG_TEXT. Keep callback descriptors and their text valid until the content callback returns. The chart call copies its inputs, so the temporary series array may then be destroyed. Initialize measurement state and load any sampling preferences before starting a worker. Save preferences through the mod's configuration mechanism; sample history is temporary and is not saved automatically.

Retain the host module while the client and the helper are in use. A false Connect result means the mod should keep its textual fallback. A false Sample result may mean the chart was removed or its series configuration changed. Stop and join sampling workers before removing the chart or unregistering. Concurrently destroying the client or the helper without synchronizing the sampling worker is a data race, and calling either of them after the host unloads can execute freed memory. Destroy the helper after the workers stop and before releasing the host reference. Republish translated labels when the active language changes; replacing a chart also replaces its sample history.
