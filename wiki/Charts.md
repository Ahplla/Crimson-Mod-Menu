# Charts

A chart shows a value over time on a settings page, such as frame time, ping, memory use or any other sampled measurement. The set_item_chart and push_chart_sample members of CrimsonModMenuApiV1 attach chart data to an existing LONG_TEXT row and stream samples into it. Check each member with CRIMSON_API_HAS after the single API negotiation. API version 1, the control type list and registration ABI remain unchanged.

## The placeholder row

Register the chart's row as an ordinary CRIMSON_CONTROL_LONG_TEXT item. Its title becomes the chart title. Its description is the fallback for an older host: a host without the chart members shows the row as plain text, so write a useful textual summary there, such as "Ping: 42 ms". LONG_TEXT suits this best because it is read only, never focusable, stores no value and needs no value callbacks.

When the host supports charts, it draws the chart in place of the description. Charts attached to any other control type are stored but not drawn. When the chart members are unavailable, keep the description current with update_item at a modest rate instead.

## Setting a chart

set_item_chart(mod_id, tab_key, item_key, chart) copies the complete description and any initial values before returning. Pass a null chart to remove it. It returns 1 when accepted and 0 for invalid arguments, an unregistered mod or the CRIMSON_CHART_MAX_PER_MOD (256) charts per mod limit. A rejected call keeps the previous chart. A chart can be set before or after its tab content is loaded, survives content refreshes and language changes, and is removed when the mod unregisters or replaces its registration.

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

When more initial values than capacity are given, the newest ones are kept. Calling the function again replaces the configuration and sample history. Publish new samples through push_chart_sample to preserve existing history.

## Streaming samples

push_chart_sample(mod_id, tab_key, item_key, series_index, value) appends one sample. Once the buffer is full, each sample replaces the oldest. It returns 0 when no chart is set for the row or the series index is out of range. Samples may be submitted from any thread, including once per frame. The menu presents new samples when the row is visible. Coordinate calls with replacement and removal of the chart.

NaN and infinite values are stored as gaps. A line or area breaks at a gap, a bar is omitted, and gaps never affect scaling.

## Appearance

The chart is an extension control using game colors and the row's native background, the title at the top left and the current value at the top right in gold. With more than one series, a separate legend below the title shows each series' color, label and current value. Long labels clip inside their columns. The maximum and minimum of the vertical range are labeled at the right, and subtle grid lines divide the plot into thirds, with a slightly brighter bottom axis and zero line. The newest sample sits at the right edge, so a partly filled buffer grows in from the right.

A one-row chart is a compact sparkline: the title on the left, the plot in the control column and the current value at the right, without range labels or legend. Automatic bounds add a small margin. A constant series is drawn as a flat line through the middle. Bar charts include zero unless a bound is fixed. A chart without finite samples shows the localized text "No data". All sizes follow the menu's normal screen scaling.

## Example

```cpp
struct FrameChart {
    CrimsonModMenuSetItemChartFn setChart = nullptr;
    CrimsonModMenuPushChartSampleFn push = nullptr;

    bool Connect(const CrimsonModMenuApiV1& api) {
        setChart = nullptr; push = nullptr;
        if (!CRIMSON_API_HAS(api, set_item_chart) || !CRIMSON_API_HAS(api, push_chart_sample)) return false;
        setChart = api.set_item_chart;
        push = api.push_chart_sample;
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
        if (!setChart("example_perf", "stats", "frame_time", &chart)) { setChart = nullptr; push = nullptr; return false; }
        return true;
    }

    bool Sample(float cpuMs, float gpuMs) const {
        if (!push) return false;
        const bool cpuOk = push("example_perf", "stats", "frame_time", 0, cpuMs) == 1;
        const bool gpuOk = push("example_perf", "stats", "frame_time", 1, gpuMs) == 1;
        return cpuOk && gpuOk;
    }
};
```

Negotiate the API and register example_perf before passing that table to Connect. Publish frame_time as LONG_TEXT. Keep callback descriptors and their text valid until the content callback returns. The chart call copies its inputs, so the temporary series array may then be destroyed. Initialize measurement state and load any sampling preferences before starting a worker. Save preferences through the mod's configuration mechanism; sample history is temporary and is not saved automatically.

Retain the host module while using the function pointers. A false Connect result means the mod should keep its textual fallback. A false Sample result may mean the chart was removed or its series configuration changed. Stop and join sampling workers before removing the chart or unregistering. Concurrently resetting these pointers without synchronizing the sampling worker is a data race. Calling them after the host unloads can execute freed memory. Clear both pointers after workers stop and before releasing the host reference. Republish translated labels when the active language changes; replacing a chart also replaces its sample history.
