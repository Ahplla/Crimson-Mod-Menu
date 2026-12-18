// 极简 C++ 示例模组：演示使用 crimson::App、crimson::Setting 与 crimson::ModRunner 自动处理连接、持久化、线程安全、异常隔离与安全启动。
// 另附一个自有的滤镜演示叠加层：五种图层滤镜（模糊/投影/色彩矩阵/着色/噪点）、Porter-Duff 混合模式、
// 形状渐变、游戏帧底图模糊（include_game_frame）与命名离屏表面（@aux/@aux2）。演示内容全部绘制在
// 模组自己的叠加层上，不改动宿主菜单自身的外观。
// Minimal C++ starter mod: demonstrates crimson::App, crimson::Setting and crimson::ModRunner for automatic connection, persistence, thread safety, exception containment and safe bootstrap.
// Also ships a mod-owned filter demo overlay: the five layer filters (blur/shadow/colour matrix/tint/noise),
// Porter-Duff blend modes, shape gradients, game-frame backdrop blur (include_game_frame) and named
// offscreen surfaces (@aux/@aux2). Everything draws on the mod's own overlay layer; the host menu's own
// appearance is never touched.
#include "crimson_mod_menu.hpp"

#include <array>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

// 线程安全设置容器：游戏线程与菜单回调可随时并发读写，无数据竞争。
// Thread-safe setting containers: gameplay threads and menu callbacks can read and write concurrently without data races.
crimson::Setting<bool> g_enabled{true};
crimson::Setting<float> g_damage_scale{1.5f};
crimson::Setting<int> g_mode{0};
crimson::Setting<std::string> g_toggle_key{"F8"};
// 颜色设置保持 sRGB；HDR10 下宿主在线性空间合成菜单，模组无需自行处理传递函数。
// Color settings stay in sRGB; under HDR10 the host composites the menu in linear space,
// so mods must not apply their own gamma or transfer-function handling.
crimson::Setting<CrimsonColorRGBA> g_accent_color{CrimsonColorRGBA{255, 200, 80, 255}};

// 滤镜演示叠加层的图层 id 与开关设置（菜单里的 Toggle 绑定它，渲染回调读它）。
// Layer id and enable switch of the filter demo overlay (bound to the menu Toggle, read by the render callback).
constexpr const char* kFilterDemoLayer = "filter_demo";
crimson::Setting<bool> g_filter_demo{true};

// 每组演示批次的提交失败只记录一次，避免渲染循环里每帧刷日志。
// Each demo batch logs a refused submission only once instead of spamming the log every frame.
struct DemoSubmitReport {
    std::atomic<bool> chrome{false};
    std::atomic<bool> filters{false};
    std::atomic<bool> blend{false};
    std::atomic<bool> gameFrame{false};
    std::atomic<bool> offscreen{false};
    std::atomic<bool> backendLogged{false};
};
DemoSubmitReport g_demoReport;

// 声明高层模组对象与加载器锁安全启动器。
// Declare the high-level mod object and the loader-lock-safe bootstrapper.
crimson::App g_app("starter_example_mod", "Starter Example Mod", "1.0.0", "Example Author");
crimson::ModRunner g_runner;
std::atomic<bool> g_startupDone{false};
std::atomic<HMODULE> g_registrationRef{nullptr};

// 托管 Hook 原函数指针示例（实际模组替换为真实游戏函数签名与特征码）。
// Example managed hook original pointer (replace with a real game signature and pattern in production mods).
using GameplayTickFn = void (*)(void*, float);
GameplayTickFn g_orig_tick = nullptr;

void DetourGameplayTick(void* self, float dt) {
    if (g_enabled.Get() && g_app.IsEnabled()) {
        // 在此处安全读取 g_damage_scale.Get() 与 g_mode.Get()。
        // Safely read g_damage_scale.Get() and g_mode.Get() here.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

// ---------------------------------------------------------------------------
// 滤镜 / 混合 / 渐变 / 离屏表面演示叠加层。
// Filter / blend / gradient / offscreen-surface demo overlay.
//
// 路线说明（面向读代码的人，也对应宿主 src/api/cmm_api_v1.cpp 的真实行为）：
// Routing notes (matching the host's actual behavior in src/api/cmm_api_v1.cpp):
// - 叠加层回调在单位变换下运行，逻辑坐标即设备像素；模组被禁用时宿主自动跳过本层。
//   Overlay callbacks run under an identity transform (logical == device pixels); the host skips
//   this layer automatically while the mod is disabled.
// - 含文字命令的批次走“直通路线”；非普通混合模式、形状渐变字段、离屏作用域只有在
//   “GPU 实例批次路线”（D3D11/D3D12）才被接受。因此所有使用这些特性的批次必须保持无文字，
//   标题文字单独放在第一个批次里。
//   Batches carrying text take the direct route; non-normal blend modes, gradient paint fields and
//   offscreen scopes are only accepted on the GPU instance-batch route (D3D11/D3D12). Every batch
//   using those features therefore stays text-free; captions live in the first batch alone.
// - C++ 封装的 DrawList::Layer() 用 STATE_POP 收尾，而 GPU 批次路线只有 CRIMSON_DRAW_LAYER_END
//   才会闭合图层操作（STATE_POP 只弹状态栈），未闭合的图层会让整帧叠加层渲染失败。所以演示
//   直接手工构造 LAYER_BEGIN/LAYER_END 命令对，两条路线都能正确闭合。
//   The wrapper's DrawList::Layer() closes with STATE_POP, but on the GPU batch route only
//   CRIMSON_DRAW_LAYER_END closes a layer operation (STATE_POP pops the state stack only); an
//   unclosed layer breaks the whole overlay frame. The demo therefore builds explicit
//   LAYER_BEGIN/LAYER_END pairs, which close correctly on both routes.
// ---------------------------------------------------------------------------

void ReportDemoSubmit(std::atomic<bool>& flag, bool ok, const char* what) {
    if (ok || flag.exchange(true, std::memory_order_relaxed)) return;
    char message[256];
    std::snprintf(message, sizeof(message),
                  "Filter demo: %s batch was refused by the host (submit returned 0).", what);
    g_app.LogError(message, "filter_demo");
}

// 手工拼装的图层作用域：持有所属的层描述、滤镜链、绘制参数与一对 BEGIN/END 命令。
// 所有指针在同步提交返回前保持有效；对象不可复制/移动（内部指针指向自身成员）。
// Hand-rolled layer scope: owns the layer descriptor, filter chain, paint block and the
// BEGIN/END command pair. All pointers stay valid until the synchronous submission returns;
// the object must not be copied or moved (internal pointers point at its own members).
struct DemoLayerScope {
    CrimsonLayerEffect effect{};
    std::vector<CrimsonLayerFilter> filters;
    CrimsonDrawPaint paint{};
    CrimsonDrawCommand begin{};
    CrimsonDrawCommand end{};

    DemoLayerScope(crimson::Point a, crimson::Point b, float opacity,
                   std::initializer_list<crimson::LayerFilter> chain, bool gameFrame) {
        for (const auto& filter : chain) filters.push_back(filter.value);
        effect.struct_size = sizeof(effect);
        effect.left = a.x; effect.top = a.y; effect.right = b.x; effect.bottom = b.y;
        effect.opacity = opacity;
        effect.filter_count = static_cast<uint32_t>(filters.size());
        effect.filters = filters.empty() ? nullptr : filters.data();
        effect.include_game_frame = gameFrame ? 1 : 0;
        paint.struct_size = sizeof(paint);
        paint.blend_mode = CRIMSON_BLEND_NORMAL;
        paint.gradient_mode = CRIMSON_GRADIENT_AXIS;
        paint.layer = &effect;
        begin.kind = CRIMSON_DRAW_LAYER_BEGIN;
        begin.left = a.x; begin.top = a.y; begin.right = b.x; begin.bottom = b.y;
        begin.paint = &paint;
        begin.state[0] = opacity;
        end.kind = CRIMSON_DRAW_LAYER_END;
    }
    DemoLayerScope(const DemoLayerScope&) = delete;
    DemoLayerScope& operator=(const DemoLayerScope&) = delete;
};

// 把 DrawList 录制的命令复制进手工批次数组。DrawList 必须活到提交返回（其 paint/路径指针被借用）。
// Copy a DrawList's recorded commands into a hand-built batch array. The DrawList must stay alive
// until the submission returns (its paint/path pointers are borrowed).
void AppendRecorded(std::vector<CrimsonDrawCommand>& out, const crimson::DrawList& content) {
    const auto& recorded = content.Commands();
    out.insert(out.end(), recorded.begin(), recorded.end());
}

void RenderFilterDemo(const CrimsonOverlayRenderContext& ctx) {
    crimson::Client& client = g_app.Client();

    // 首次渲染时记录一次后端能力：游戏帧底图只有 Present 后端（被钩的 D3D11/D3D12 呈现路径）提供，
    // 其余后端含 include_game_frame 的整批会被拒绝（返回 0）。
    // Log the backend capability once: only the Present backend (the hooked D3D11/D3D12 present
    // path) provides the game-frame copy; other backends refuse any batch carrying
    // include_game_frame (submit returns 0).
    if (!g_demoReport.backendLogged.exchange(true, std::memory_order_relaxed)) {
        if (client.GetOverlayBackend() == CRIMSON_OVERLAY_BACKEND_PRESENT) {
            g_app.LogInfo("Filter demo: Present backend detected; include_game_frame backdrop blur is active "
                          "(the frame copy arms one frame ahead, so the first frame may show the panel "
                          "before the backdrop arrives).",
                          "filter_demo");
        } else {
            g_app.LogWarn("Filter demo: the current overlay backend refuses include_game_frame layers; "
                          "the game-frame backdrop panel requires the Present backend.", "filter_demo");
        }
    }

    // 面板网格：两列四行；屏幕太小时整组跳过。
    // Panel grid: two columns by four rows; skip the whole demo on small screens.
    if (ctx.width < 640.0f || ctx.height < 660.0f) return;
    constexpr float kPanelW = 280.0f, kPanelH = 140.0f;
    const float colX[2] = {24.0f, 24.0f + kPanelW + 16.0f};
    const float rowY[4] = {24.0f, 24.0f + (kPanelH + 14.0f), 24.0f + 2.0f * (kPanelH + 14.0f),
                           24.0f + 3.0f * (kPanelH + 14.0f)};
    const auto panel = [&](int col, int row) {
        const crimson::Point a{colX[col], rowY[row]};
        return std::pair<crimson::Point, crimson::Point>{a, {a.x + kPanelW, a.y + kPanelH}};
    };

    const CrimsonColorRGBA kTitleColor{237, 201, 125, 255};
    const CrimsonColorRGBA kCaptionColor{168, 168, 176, 255};

    // 批次 1：面板底板与标题文字。含文字 → 走直通路线，普通图形与文字在该路线完全支持。
    // Batch 1: backplates and captions. Carries text, so it takes the direct route, which fully
    // supports plain shapes and text.
    {
        crimson::DrawList chrome;
        crimson::Paint backplate;
        backplate.color = CrimsonColorRGBA{14, 14, 18, 225};
        CrimsonDrawTextParams titleStyle{};
        titleStyle.struct_size = sizeof(CrimsonDrawTextParams);
        titleStyle.font_size = 14.0f;
        titleStyle.color = &kTitleColor;
        titleStyle.shadowed = 1;
        CrimsonDrawTextParams captionStyle{};
        captionStyle.struct_size = sizeof(CrimsonDrawTextParams);
        captionStyle.font_size = 11.0f;
        captionStyle.color = &kCaptionColor;
        captionStyle.shadowed = 0;
        const char* titles[8] = {"Layer Blur", "Drop Shadow", "Game Frame Backdrop", "Blend Modes",
                                 "Shape Gradients", "Noise Filter", "Color Matrix + Tint",
                                 "Offscreen @aux/@aux2"};
        const char* captions[8] = {
            "Own-content gaussian blur - frosted glass",
            "CRIMSON_LAYER_SHADOW: offset, radius, color",
            "include_game_frame + blur - blurs the live game screen",
            "Multiply / Screen / Add over a gray backdrop",
            "Radial circle + conic rounded rect (mirror tiling)",
            "Deterministic film grain (amount + seed)",
            "Sepia matrix chained with a warm tint",
            "Named surfaces sampled as bitmaps, Add blend"};
        for (int i = 0; i < 8; ++i) {
            const auto cells = panel(i % 2, i / 2);
            const crimson::Point a = cells.first, b = cells.second;
            chrome.Rect(a, b, backplate, 10.0f);
            chrome.Text({a.x + 12.0f, a.y + 7.0f}, {b.x - 12.0f, a.y + 25.0f}, titles[i], &titleStyle);
            chrome.Text({a.x + 12.0f, a.y + 26.0f}, {b.x - 12.0f, a.y + 44.0f}, captions[i], &captionStyle);
        }
        ReportDemoSubmit(g_demoReport.chrome, client.Submit(chrome), "panel chrome");
    }

    // 批次 2：四种图层滤镜面板（模糊、投影、噪点、色彩矩阵+着色）。手工 LAYER_BEGIN/LAYER_END
    // 成对出现且批次无文字 → 整批委托进 GPU 实例批次，滤镜在 D3D11/D3D12 上真实执行。
    // Batch 2: four layer-filter panels (blur, shadow, noise, colour matrix + tint). Hand-rolled
    // LAYER_BEGIN/LAYER_END pairs and no text, so the batch delegates to the GPU instance batch
    // where the filters really run on D3D11/D3D12.
    {
        const auto blurPanel = panel(0, 0);
        const auto shadowPanel = panel(1, 0);
        const auto noisePanel = panel(1, 2);
        const auto gradePanel = panel(0, 3);

        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList blurContent, shadowContent, noiseContent, gradeContent;

        DemoLayerScope blurLayer(blurPanel.first, blurPanel.second, 1.0f,
                                 {crimson::LayerFilter::Blur(7.0f, 0.5f, CRIMSON_BLUR_EDGE_CLAMP)}, false);
        DemoLayerScope shadowLayer(shadowPanel.first, shadowPanel.second, 1.0f,
                                   {crimson::LayerFilter::Shadow(9.0f, {7.0f, 9.0f},
                                                                 CrimsonColorRGBA{0, 0, 0, 255}, 0.0f)},
                                   false);
        DemoLayerScope noiseLayer(noisePanel.first, noisePanel.second, 1.0f,
                                  {crimson::LayerFilter::Noise(0.35f, 20260601u)}, false);
        // 颜色矩阵布局：5 行 × 4 列行主序，前四行是 R/G/B/A 输出对 (R,G,B,A) 输入的系数，
        // 最后一行是加性偏移（与宿主滤镜着色器、像素测试及 CPU 的 Surface::ColorMatrix 一致）。
        // Matrix layout: 5 rows x 4 columns, row-major; the first four rows hold the R/G/B/A output
        // coefficients over (R,G,B,A) inputs and the last row is the additive offset (matches the
        // host filter shader, its pixel tests and the CPU Surface::ColorMatrix helper).
        const std::array<float, 20> kSepia = {
            0.393f, 0.769f, 0.189f, 0.0f, // R out
            0.349f, 0.686f, 0.168f, 0.0f, // G out
            0.272f, 0.534f, 0.131f, 0.0f, // B out
            0.0f,   0.0f,   0.0f,   1.0f, // A out
            0.0f,   0.0f,   0.0f,   0.0f  // additive
        };
        // 着色色按 API 约定取直通 alpha 的暖色（alpha 即强度）。注意：当前宿主在
        // ApplyLayerFilters 里把滤镜颜色分量当原始 0..255 乘数使用（未像其它颜色通路一样除 255），
        // 因此着色面板可能过曝；这是宿主侧的归一化问题，本模组按 API 约定传值。
        // The tint colour follows the API contract (straight alpha, alpha = amount). Note: the
        // current host builds the tint matrix from raw 0..255 components in ApplyLayerFilters
        // (no /255 normalization like every other colour path), so the tint panel may render
        // saturated; that is a host-side normalization issue, and this mod passes values per the
        // API contract.
        DemoLayerScope gradeLayer(gradePanel.first, gradePanel.second, 1.0f,
                                  {crimson::LayerFilter::ColorMatrix(kSepia, 1.0f),
                                   crimson::LayerFilter::Tint(CrimsonColorRGBA{255, 190, 120, 90})},
                                  false);

        // (0,0) 模糊：层内容是清晰的彩色圆，模糊滤镜把它们柔化成磨砂玻璃质感。
        // (0,0) Blur: sharp colored circles as layer content; the filter softens them into frost.
        commands.push_back(blurLayer.begin);
        {
            const crimson::Point centers[3] = {{blurPanel.first.x + 82.0f, blurPanel.first.y + 88.0f},
                                               {blurPanel.first.x + 142.0f, blurPanel.first.y + 88.0f},
                                               {blurPanel.first.x + 202.0f, blurPanel.first.y + 88.0f}};
            const CrimsonColorRGBA colors[3] = {{255, 84, 84, 255}, {84, 255, 150, 255}, {96, 160, 255, 255}};
            for (int i = 0; i < 3; ++i) {
                crimson::Paint dot;
                dot.color = colors[i];
                blurContent.Circle(centers[i], 36.0f, dot);
            }
            crimson::Paint frost;
            frost.color = CrimsonColorRGBA{255, 255, 255, 38};
            blurContent.Rect({blurPanel.first.x + 10.0f, blurPanel.first.y + 48.0f},
                             {blurPanel.second.x - 10.0f, blurPanel.second.y - 10.0f}, frost, 8.0f);
        }
        AppendRecorded(commands, blurContent);
        commands.push_back(blurLayer.end);

        // (1,0) 投影：不透明卡片与金色圆点；投影画在父目标上、内容之下，边界外也可见。
        // (1,0) Shadow: an opaque card and a gold disc; the shadow lands on the parent target
        // beneath the content and stays visible outside the layer bounds.
        commands.push_back(shadowLayer.begin);
        {
            crimson::Paint card;
            card.color = CrimsonColorRGBA{235, 235, 240, 255};
            shadowContent.Rect({shadowPanel.first.x + 38.0f, shadowPanel.first.y + 56.0f},
                               {shadowPanel.second.x - 38.0f, shadowPanel.second.y - 18.0f}, card, 8.0f);
            crimson::Paint disc;
            disc.color = CrimsonColorRGBA{237, 201, 125, 255};
            shadowContent.Circle({shadowPanel.first.x + 140.0f, shadowPanel.first.y + 92.0f}, 15.0f, disc);
        }
        AppendRecorded(commands, shadowContent);
        commands.push_back(shadowLayer.end);

        // (1,2) 噪点：平坦灰面最容易看清确定性胶片颗粒（同种子同像素结果恒定）。
        // (1,2) Noise: flat gray areas show the deterministic film grain best (same seed, same
        // pixel, same result).
        commands.push_back(noiseLayer.begin);
        {
            crimson::Paint gray;
            gray.color = CrimsonColorRGBA{150, 150, 156, 255};
            noiseContent.Rect({noisePanel.first.x + 10.0f, noisePanel.first.y + 48.0f},
                              {noisePanel.second.x - 10.0f, noisePanel.second.y - 10.0f}, gray, 8.0f);
            crimson::Paint band;
            band.color = CrimsonColorRGBA{88, 88, 94, 255};
            noiseContent.Rect({noisePanel.first.x + 10.0f, noisePanel.first.y + 92.0f},
                              {noisePanel.second.x - 10.0f, noisePanel.first.y + 110.0f}, band);
        }
        AppendRecorded(commands, noiseContent);
        commands.push_back(noiseLayer.end);

        // (0,3) 色彩矩阵 + 着色：四条彩虹色带先经棕褐矩阵再叠暖色着色。
        // (0,3) Colour matrix + tint: four rainbow stripes go through the sepia matrix and then
        // the warm tint.
        commands.push_back(gradeLayer.begin);
        {
            const CrimsonColorRGBA stripes[4] = {{220, 60, 60, 255}, {60, 200, 90, 255},
                                                 {70, 110, 230, 255}, {230, 210, 70, 255}};
            for (int i = 0; i < 4; ++i) {
                crimson::Paint stripe;
                stripe.color = stripes[i];
                const float x0 = gradePanel.first.x + 10.0f + 65.0f * static_cast<float>(i);
                gradeContent.Rect({x0, gradePanel.first.y + 48.0f},
                                  {x0 + 65.0f, gradePanel.second.y - 10.0f}, stripe);
            }
        }
        AppendRecorded(commands, gradeContent);
        commands.push_back(gradeLayer.end);

        ReportDemoSubmit(g_demoReport.filters,
                         client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "layer filter panels");
    }

    // 批次 3：混合模式与形状渐变。纯 DrawList 图形、无文字无图层 → 整批走 GPU 路线；非普通
    // 混合模式与渐变字段只有在该路线才被接受（直通路线会整批拒绝）。
    // Batch 3: blend modes and shape gradients. Plain DrawList shapes with no text and no layers,
    // so the batch takes the GPU route - the only route accepting non-normal blend modes and
    // gradient paint fields (the direct route refuses the whole batch).
    {
        crimson::DrawList batch;

        // (1,1) 混合模式：灰色底板上三个重叠圆分别用 Multiply / Screen / Add。
        // (1,1) Blend modes: three overlapping circles with Multiply / Screen / Add over gray.
        {
            const auto cells = panel(1, 1);
            const crimson::Point a = cells.first, b = cells.second;
            crimson::Paint backdrop;
            backdrop.color = CrimsonColorRGBA{120, 120, 128, 255};
            batch.Rect({a.x + 10.0f, a.y + 48.0f}, {b.x - 10.0f, b.y - 10.0f}, backdrop, 8.0f);
            const auto dot = [&](float dx, CrimsonColorRGBA color, crimson::Blend mode) {
                crimson::Paint paint;
                paint.color = color;
                paint.blend = mode;
                batch.Circle({a.x + dx, a.y + 94.0f}, 38.0f, paint);
            };
            dot(95.0f, CrimsonColorRGBA{235, 70, 70, 255}, crimson::Blend::Multiply);
            dot(145.0f, CrimsonColorRGBA{70, 235, 130, 255}, crimson::Blend::Screen);
            dot(195.0f, CrimsonColorRGBA{90, 130, 255, 255}, crimson::Blend::Add);
        }

        // (0,2) 形状渐变：径向渐变圆 + 圆锥渐变圆角矩形（镜像平铺、重复 2 次）。
        // (0,2) Shape gradients: a radial-gradient circle and a conic-gradient rounded rect
        // (mirror tiling, repeated twice).
        {
            const auto cells = panel(0, 2);
            const crimson::Point a = cells.first, b = cells.second;
            crimson::Paint radial;
            radial.color = CrimsonColorRGBA{255, 205, 90, 255};       // 第一色标 / first stop
            radial.colorSecondary = CrimsonColorRGBA{110, 40, 190, 255}; // 第二色标 / second stop
            radial.gradientEnabled = true;
            radial.gradient = crimson::Gradient::Radial;
            radial.tiling = crimson::Tile::Clamp;
            batch.Circle({a.x + 76.0f, a.y + 94.0f}, 44.0f, radial);

            crimson::Paint conic;
            conic.color = CrimsonColorRGBA{80, 220, 255, 255};
            conic.colorSecondary = CrimsonColorRGBA{255, 90, 160, 255};
            conic.gradientEnabled = true;
            conic.gradient = crimson::Gradient::Conic;
            conic.gradientAngle = 0.5f;
            conic.tiling = crimson::Tile::Mirror;
            conic.repeatScale = 2.0f;
            batch.Rect({a.x + 142.0f, a.y + 52.0f}, {b.x - 14.0f, b.y - 14.0f}, conic, 10.0f);
        }

        ReportDemoSubmit(g_demoReport.blend, client.Submit(batch), "blend/gradient panels");
    }

    // 批次 4：游戏帧底图模糊（本演示的重点）。include_game_frame=1 让 Present 后端在绘制前把
    // 本帧游戏画面整帧拷进宿主纹理、渲染时铺进层目标，模糊滤镜因此连真实的游戏屏幕一起处理——
    // 面板背后是货真价实的游戏画面模糊，不是模拟效果。独立提交并检查返回值：非 Present 后端
    // 会整批拒绝（返回 0），这里只记录一次错误，不影响其它演示批次。副本需求提前一帧声明，
    // 因此第一帧可能还没有底图；HDR PQ 下副本格式与层目标不一致时宿主按既有口径降级并记录日志。
    // Batch 4: game-frame backdrop blur (the point of this demo). include_game_frame=1 makes the
    // Present backend copy the whole game frame into a host texture before drawing and seed it
    // into the layer target, so the blur filter processes the real game screen behind the panel -
    // not a simulated effect. Submitted and checked separately: non-Present backends refuse the
    // whole batch (returns 0), which is logged once here without affecting the other batches. The
    // copy demand arms one frame ahead, so the first frame may lack the backdrop; under HDR PQ a
    // format mismatch makes the host degrade the layer with a logged line.
    {
        const auto cells = panel(0, 1);
        const crimson::Point a = cells.first, b = cells.second;
        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList content;
        DemoLayerScope layer(a, b, 1.0f,
                             {crimson::LayerFilter::Blur(14.0f, 0.6f, CRIMSON_BLUR_EDGE_CLAMP)}, true);
        commands.push_back(layer.begin);
        crimson::Paint frost;
        frost.color = CrimsonColorRGBA{255, 255, 255, 30};
        content.Rect({a.x + 8.0f, a.y + 48.0f}, {b.x - 8.0f, b.y - 8.0f}, frost, 8.0f);
        crimson::Paint edge;
        edge.color = CrimsonColorRGBA{255, 255, 255, 110};
        edge.stroke = 1.5f;
        content.Rect({a.x + 8.0f, a.y + 48.0f}, {b.x - 8.0f, b.y - 8.0f}, edge, 8.0f);
        AppendRecorded(commands, content);
        commands.push_back(layer.end);
        ReportDemoSubmit(g_demoReport.gameFrame,
                         client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "game-frame backdrop blur");
    }

    // 批次 5：命名离屏表面 @aux/@aux2。C++ 的 DrawList 没有离屏作用域的封装，这里直接构造
    // OFFSCREEN_BEGIN/END 与 SURFACE_REGION 命令：先把内容画进命名表面（与主目标同尺寸、跨帧复用），
    // 再把表面的一块像素区域当位图采样回主目标，第二块与第一块重叠并用 Add 混合叠加。
    // 批次无文字 → 走 GPU 实例批次路线，离屏表面只有在该路线实现（D3D11/D3D12）。
    // Batch 5: named offscreen surfaces @aux/@aux2. The C++ DrawList has no offscreen-scope
    // wrapper, so the demo builds OFFSCREEN_BEGIN/END and SURFACE_REGION commands directly:
    // content is drawn into the named surfaces first (same size as the main target, reused across
    // frames), then a pixel region of each surface is sampled back into the main target as a
    // bitmap, the second overlapping the first with Add blending. No text, so the batch takes the
    // GPU instance-batch route - the only route implementing named offscreen surfaces (D3D11/D3D12).
    {
        const auto cells = panel(1, 3);
        const crimson::Point a = cells.first, b = cells.second;
        // 采样源区域（表面像素坐标；叠加层回调在单位变换下运行，逻辑坐标即设备像素）。
        // Source regions in surface pixels; overlay callbacks run under an identity transform, so
        // logical coordinates are device pixels here.
        const float rcW = 210.0f, rcH = 140.0f;
        const float rcX = ctx.width * 0.5f - rcW * 0.5f;
        const float rcY = ctx.height * 0.5f - rcH * 0.5f;
        const float rc2X = rcX + 130.0f, rc2Y = rcY + 90.0f;

        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList auxContent, aux2Content;

        // @aux：按色清屏后画三个亮色圆与两条白色斜线。
        // @aux: clear to a colour, then three bright circles and two white diagonal streaks.
        CrimsonDrawPaint auxPaint{};
        auxPaint.struct_size = sizeof(auxPaint);
        auxPaint.surface = "@aux";
        auxPaint.flags = CRIMSON_PAINT_CLEAR;
        CrimsonDrawCommand auxBegin{};
        auxBegin.kind = CRIMSON_DRAW_OFFSCREEN_BEGIN;
        auxBegin.left = a.x; auxBegin.top = a.y; auxBegin.right = b.x; auxBegin.bottom = b.y; // 包围框被忽略 / bounds ignored
        auxBegin.color = CrimsonColorRGBA{18, 22, 40, 255}; // 清屏色按预乘 BGRA 原样写入 / verbatim premultiplied BGRA clear
        auxBegin.paint = &auxPaint;
        commands.push_back(auxBegin);
        {
            const CrimsonColorRGBA dotColors[3] = {{255, 90, 90, 255}, {90, 255, 150, 255}, {100, 150, 255, 255}};
            for (int i = 0; i < 3; ++i) {
                crimson::Paint dot;
                dot.color = dotColors[i];
                auxContent.Circle({rcX + 55.0f + 50.0f * static_cast<float>(i), rcY + 70.0f}, 30.0f, dot);
            }
            crimson::Paint streak;
            streak.color = CrimsonColorRGBA{255, 255, 255, 110};
            streak.stroke = 3.0f;
            auxContent.Line({rcX + 12.0f, rcY + 128.0f}, {rcX + 198.0f, rcY + 12.0f}, streak);
            auxContent.Line({rcX + 12.0f, rcY + 92.0f}, {rcX + 150.0f, rcY + 12.0f}, streak);
        }
        AppendRecorded(commands, auxContent);
        CrimsonDrawCommand auxEnd{};
        auxEnd.kind = CRIMSON_DRAW_OFFSCREEN_END;
        commands.push_back(auxEnd);

        // @aux2：透明清屏后画一个粗圆环与一个洋红圆盘。
        // @aux2: transparent clear, then a bold ring and a magenta disc.
        CrimsonDrawPaint aux2Paint{};
        aux2Paint.struct_size = sizeof(aux2Paint);
        aux2Paint.surface = "@aux2";
        aux2Paint.flags = CRIMSON_PAINT_CLEAR;
        CrimsonDrawCommand aux2Begin{};
        aux2Begin.kind = CRIMSON_DRAW_OFFSCREEN_BEGIN;
        aux2Begin.left = a.x; aux2Begin.top = a.y; aux2Begin.right = b.x; aux2Begin.bottom = b.y;
        aux2Begin.color = CrimsonColorRGBA{0, 0, 0, 0};
        aux2Begin.paint = &aux2Paint;
        commands.push_back(aux2Begin);
        {
            crimson::Paint ring;
            ring.color = CrimsonColorRGBA{255, 220, 90, 255};
            ring.stroke = 6.0f;
            aux2Content.Circle({rc2X + 105.0f, rc2Y + 70.0f}, 42.0f, ring);
            crimson::Paint disc;
            disc.color = CrimsonColorRGBA{255, 80, 200, 255};
            aux2Content.Circle({rc2X + 70.0f, rc2Y + 95.0f}, 20.0f, disc);
        }
        AppendRecorded(commands, aux2Content);
        CrimsonDrawCommand aux2End{};
        aux2End.kind = CRIMSON_DRAW_OFFSCREEN_END;
        commands.push_back(aux2End);

        // 采样回主目标：210x140（3:2）的源区域映射到 108x72 的预览框；第二块与第一块重叠并用
        // Add 混合，重叠处能直接看到叠加效果。tint 全零表示不着色。
        // Sample back into the main target: the 210x140 (3:2) source regions map onto 108x72
        // preview boxes; the second overlaps the first and blends with Add so the overlap shows
        // the additive result directly. An all-zero tint means no tinting.
        CrimsonDrawPaint sampleAux{};
        sampleAux.struct_size = sizeof(sampleAux);
        sampleAux.surface = "@aux";
        sampleAux.surface_source[0] = rcX;
        sampleAux.surface_source[1] = rcY;
        sampleAux.surface_source[2] = rcX + rcW;
        sampleAux.surface_source[3] = rcY + rcH;
        CrimsonDrawCommand sampleA{};
        sampleA.kind = CRIMSON_DRAW_SURFACE_REGION;
        sampleA.left = a.x + 14.0f; sampleA.top = a.y + 50.0f;
        sampleA.right = sampleA.left + 108.0f; sampleA.bottom = sampleA.top + 72.0f;
        sampleA.paint = &sampleAux;
        commands.push_back(sampleA);

        CrimsonDrawPaint sampleAux2{};
        sampleAux2.struct_size = sizeof(sampleAux2);
        sampleAux2.surface = "@aux2";
        sampleAux2.blend_mode = CRIMSON_BLEND_ADD;
        sampleAux2.surface_source[0] = rc2X;
        sampleAux2.surface_source[1] = rc2Y;
        sampleAux2.surface_source[2] = rc2X + rcW;
        sampleAux2.surface_source[3] = rc2Y + rcH;
        CrimsonDrawCommand sampleB{};
        sampleB.kind = CRIMSON_DRAW_SURFACE_REGION;
        sampleB.left = a.x + 80.0f; sampleB.top = a.y + 62.0f;
        sampleB.right = sampleB.left + 108.0f; sampleB.bottom = sampleB.top + 72.0f;
        sampleB.paint = &sampleAux2;
        commands.push_back(sampleB);

        ReportDemoSubmit(g_demoReport.offscreen,
                         client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "offscreen @aux/@aux2 surfaces");
    }
}

void RunStarterMod(const std::atomic<bool>& stop_requested) {
    struct FinishStartup {
        ~FinishStartup() { g_startupDone.store(true, std::memory_order_release); }
    } finish;
    if (stop_requested.load(std::memory_order_acquire)) return;

    // 1. 配置模组信息、多语言与宿主托管服务（日志轮转 + INI 持久化）。
    // 1. Configure metadata, localization and host-managed services (rotated logs and INI persistence).
    g_app.Description("Minimal example showing how crimson::App handles registration, persistence, thread safety and error containment.")
         .LocalizedInfo("zho-cn", "极简示例模组", "演示使用 crimson::App 自动处理注册、持久化、线程安全与异常隔离。")
         .EnableLogging(5, CRIMSON_LOG_INFO)
         .EnablePersistence();

    // 2. 声明页签、分组与控件，直接绑定线程安全的 Setting 容器。
    // 2. Declare tabs, sections and controls bound directly to thread-safe Setting containers.
    auto general = g_app.Tab("General", "General").Localized("zho-cn", "常规");
    auto main_sec = general.Section("Main", "Main Settings").Localized("zho-cn", "主要设置");

    main_sec.Toggle("Enabled", "Enable feature", g_enabled)
            .Localized("zho-cn", "启用功能", "主开关，关闭时暂停模组效果。")
            .Description("Master switch for the example feature.")
            .Tooltip("Toggle the mod effect immediately.")
            // 在轮盘上呈现为 ON/OFF 开关；状态在菜单外改变时（如热键）需手动同步。
            // Presented as an ON/OFF toggle on the radial wheel; sync manually when the
            // state changes outside menu input (e.g. the hotkey below).
            .RadialToggle("OFF", "ON")
            .OnBoolChange([](bool on) {
                g_app.UpdateRadialToggle("General", "Enabled", on);
                g_app.LogInfo(on ? "Feature enabled" : "Feature disabled", "settings");
            });

    main_sec.Slider("DamageScale", "Damage scale", g_damage_scale, 0.25f, 5.0f, 0.25f, "%.2fx")
            .Localized("zho-cn", "伤害倍率", "调整示例倍率。")
            .Description("Multiplier applied when the feature is enabled.");

    main_sec.Dropdown("Mode", "Behavior mode", g_mode, {"Balanced", "Aggressive", "Custom"})
            .Localized("zho-cn", "行为模式", "选择运行模式。");

    main_sec.Keybind("ToggleKey", "Quick toggle key", g_toggle_key)
            .Localized("zho-cn", "快捷切换热键", "游戏内快速切换功能开关。")
            .Hotkey("quick_toggle", [](const CrimsonHotkeyEvent& e) {
                (void)e;
                const bool next = !g_enabled.Get();
                g_app.SetBool("General", "Enabled", next);
                // SetBool 不触发 on_change，菜单外的状态改变要显式同步轮盘指示。
                // SetBool does not fire on_change, so sync the wheel indicator explicitly.
                g_app.UpdateRadialToggle("General", "Enabled", next);
                g_app.Toast(next ? "Starter feature ON" : "Starter feature OFF", "Starter Example Mod");
            });

    // 颜色控件演示：绑定线程安全的 Setting<CrimsonColorRGBA>，HDR 合成由宿主负责。
    // Color control demo: bound to a thread-safe Setting<CrimsonColorRGBA>; the host handles HDR compositing.
    main_sec.Color("AccentColor", "Accent color", g_accent_color)
            .Localized("zho-cn", "强调色", "演示颜色控件与 HDR 合成。")
            .OnColorChange([](CrimsonColorRGBA c) {
                (void)c;
                g_app.LogInfo("Accent color changed", "settings");
            });

    main_sec.Button("ConfirmDemo", "Reset to recommended", "Apply", [] {
                g_app.ShowDialog(
                    "Apply Recommended",
                    "Set damage scale to 1.50x and mode to Balanced?",
                    [](CrimsonDialogResult result) {
                        if (result == CRIMSON_DIALOG_YES) {
                            g_app.SetFloat("General", "DamageScale", 1.5f);
                            g_app.SetInt("General", "Mode", 0);
                            g_app.Toast("Recommended settings applied.");
                        }
                    },
                    "Apply",
                    "Cancel");
            })
            .Localized("zho-cn", "恢复推荐配置");

    // 滤镜演示叠加层开关：叠加层在第 4 步注册，这里只负责同步启用状态。
    // Filter demo overlay switch: the layer is registered in step 4; this only syncs its enabled state.
    main_sec.Toggle("FilterDemo", "Filter demo overlay", g_filter_demo)
            .Localized("zho-cn", "滤镜演示叠加层", "在游戏画面上绘制图层滤镜、混合模式、渐变与离屏表面演示面板。")
            .Description("Draws the layer-filter, blend-mode, gradient, game-frame-backdrop and offscreen-surface demo panels over the game screen.")
            .OnBoolChange([](bool on) { g_app.SetOverlayEnabled(kFilterDemoLayer, on); });

    // 3. 在工作线程等待宿主并启动（卸载请求到达时立即取消等待）。
    // 3. Wait for the host on the worker thread and start (cancels immediately if unloading begins).
    // ModRunner holds the DLL only until this worker exits. Keep another reference
    // while the host can call back, even if a loader drops its reference early.
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&g_app), &held)) return;
    g_registrationRef.store(held);
    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) {
        FreeLibrary(g_registrationRef.exchange(nullptr));
        return;
    }
    g_app.LogInfo("Starter Example Mod initialized", "lifecycle");

    // 4. 注册滤镜演示叠加层：渲染回调逐帧拼装命令批次并提交。内容全部绘制在模组自己的叠加层上，
    //    不改动宿主菜单自身外观；模组注销时宿主自动移除该层，无需显式 RemoveOverlay。
    // 4. Register the filter demo overlay: the render callback assembles and submits command
    //    batches every frame. Everything draws on the mod's own overlay layer; the host menu's own
    //    appearance is untouched, and the host removes the layer automatically when the mod
    //    unregisters, so no explicit RemoveOverlay is needed.
    if (!g_app.SetOverlay(kFilterDemoLayer, "Filter Demo (starter mod)", &RenderFilterDemo, 5,
                          g_filter_demo.Get())) {
        g_app.LogWarn("Filter demo overlay registration failed", "filter_demo");
    }

    // 5. 一行完成扫描与多模组安全挂钩（随模组启停自动暂停，Stop 时自动移除）。
    // 5. One-line scan and multi-mod safe hook (auto-pauses when mod is disabled, auto-removed on Stop).
    // g_app.ScanAndHook("48 89 5C 24 ?? 57 48 83 EC 20", &DetourGameplayTick, &g_orig_tick, "starter_tick");
}

} // namespace

// Call from the loader's control thread while it still owns a module reference.
// On FALSE, keep the DLL loaded and retry outside callbacks and the loader lock.
extern "C" __declspec(dllexport) BOOL StarterMod_Shutdown() noexcept {
    g_runner.Detach(nullptr);
    if (!g_startupDone.load(std::memory_order_acquire)) return FALSE;
    try {
        if (!g_app.TryStop()) return FALSE;
        if (HMODULE held = g_registrationRef.exchange(nullptr)) FreeLibrary(held);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) return g_runner.Attach(module, &RunStarterMod) ? TRUE : FALSE;
    if (reason == DLL_PROCESS_DETACH) g_runner.Detach(reserved);
    return TRUE;
}
