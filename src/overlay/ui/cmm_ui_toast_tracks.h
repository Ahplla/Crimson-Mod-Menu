#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
namespace cmm::ui::toast {
struct Key { float time, value; unsigned easing; };
// [GameSeq] toastmessageview.paseq.names.tsv:5 的 _interpolationMode=10 为 OutCubic。
// [GameSeq] toastmessageview.paseq.names.tsv:5 identifies _interpolationMode=10 as OutCubic.
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.names.tsv:223 中 3 名为 Sine，但其引擎公式尚未确认。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.names.tsv:223 names 3 Sine, but its engine formula is not yet verified.
// 未验证的曲线暂用线性插值保留原始关键帧位置，属于扩展适配，不宣称原生缓动复刻。
// Unverified curves use linear interpolation to preserve authored key positions; this is an extension adaptation, not a reproduction of native easing.
inline float Sample(std::span<const Key> keys, float time) {
    if (keys.empty()) return 0;
    if (time <= keys.front().time) return keys.front().value;
    for (size_t i=1;i<keys.size();++i) if (time < keys[i].time) {
        const auto& a=keys[i-1]; const auto& b=keys[i];
        float t=(time-a.time)/(b.time-a.time);
        if (a.easing==10) t=1-std::pow(1-t,3.0f);
        return a.value+(b.value-a.value)*t;
    }
    return keys.back().value;
}
// [GameSeq] toastmessageview.paseq.json:116 DIRECTION_ROOT_ID _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] toastmessageview.paseq.json:116 DIRECTION_ROOT_ID _opacity authored keys; callers retime each phase.
inline constexpr Key ShortRoot[]{{0.000000f,0.000000f,0},{120.000000f,1.000000f,0},{10740.000000f,1.000000f,0},{10860.000000f,0.000000f,0}};
// [GameSeq] toastmessageview.paseq.json:116 DIRECTION_ROOT_ID _opacity-weight 原始关键帧；调用方按阶段重定时。
// [GameSeq] toastmessageview.paseq.json:116 DIRECTION_ROOT_ID _opacity-weight authored keys; callers retime each phase.
inline constexpr Key ShortWeight[]{{0.000000f,1.000000f,0},{9600.000000f,1.000000f,0},{10860.000000f,0.000000f,0}};
// [GameSeq] toastmessageview.paseq.json:184 ToastMessageText _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] toastmessageview.paseq.json:184 ToastMessageText _opacity authored keys; callers retime each phase.
inline constexpr Key ShortText[]{{0.000000f,0.000000f,0},{360.000000f,0.000000f,10},{3540.000000f,1.000000f,0},{9600.000000f,1.000000f,0},{10860.000000f,0.000000f,0}};
// [GameSeq] toastmessageview.paseq.json:614 ToastMessageBg1 _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] toastmessageview.paseq.json:614 ToastMessageBg1 _opacity authored keys; callers retime each phase.
inline constexpr Key ShortBg1[]{{0.000000f,0.000000f,10},{780.000000f,0.600000f,0},{3540.000000f,0.300000f,0},{9600.000000f,0.050000f,0},{10860.000000f,0.000000f,0}};
// [GameSeq] toastmessageview.paseq.json:858 ToastMessageBg0 _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] toastmessageview.paseq.json:858 ToastMessageBg0 _opacity authored keys; callers retime each phase.
inline constexpr Key ShortBg0[]{{0.000000f,0.000000f,10},{780.000000f,0.900000f,0},{3240.000000f,0.550000f,0},{9600.000000f,0.350000f,0},{10860.000000f,0.000000f,0}};
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:2545 KnowledgeMessageTextBg _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:2545 KnowledgeMessageTextBg _opacity authored keys; callers retime each phase.
inline constexpr Key PanelBg[]{{0.000000f,0.000000f,0},{480.000000f,1.000000f,0},{16560.000000f,1.000000f,0},{17040.000000f,0.000000f,0}};
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4401 KnowledgeMessageTitle _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4401 KnowledgeMessageTitle _opacity authored keys; callers retime each phase.
inline constexpr Key PanelTitle[]{{0.000000f,0.000000f,0},{4642.000000f,0.000000f,0},{5422.000000f,1.000000f,0},{15420.000000f,1.000000f,0},{16560.000000f,0.000000f,0}};
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4401 KnowledgeMessageTitle _translate-y 原始关键帧；调用方按阶段重定时。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4401 KnowledgeMessageTitle _translate-y authored keys; callers retime each phase.
inline constexpr Key PanelTitleY[]{{0.000000f,-10.000000f,0},{4642.000000f,-10.000000f,0},{5460.000000f,0.000000f,0}};
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561 KnowledgeMessageText _opacity 原始关键帧；调用方按阶段重定时。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561 KnowledgeMessageText _opacity authored keys; callers retime each phase.
inline constexpr Key PanelText[]{{0.000000f,0.000000f,0},{2675.000000f,0.000000f,0},{3455.000000f,1.000000f,0},{15420.000000f,1.000000f,0},{16560.000000f,0.000000f,0}};
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561 KnowledgeMessageText _translate-x 原始关键帧；调用方按阶段重定时。
// [GameSeq] cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561 KnowledgeMessageText _translate-x authored keys; callers retime each phase.
inline constexpr Key PanelTextX[]{{0.000000f,-55.796320f,0},{2116.000000f,-55.796320f,3},{3599.000000f,6.986699f,0},{3935.000000f,-7.753575f,0},{4250.000000f,1.338970f,0},{4620.000000f,-2.175907f,0},{4920.000000f,-0.634972f,0},{5156.000000f,-1.000000f,8}};
// 用户指定的入场、停留与退场时长分别映射完整阶段；不依赖尚未确认的引擎时钟单位。
// Map the requested entrance, hold and exit durations to whole phases, independent of engine clock units.
inline float PhaseTime(uint64_t elapsed, uint32_t inMs, uint32_t holdMs, uint32_t outMs,
                       float inEnd, float holdEnd, float end) {
    if (inMs && elapsed<inMs) return inEnd*float(elapsed)/inMs;
    elapsed-=inMs;
    if (elapsed<holdMs) return inEnd+(holdEnd-inEnd)*float(elapsed)/holdMs;
    elapsed-=holdMs;
    return outMs ? holdEnd+(end-holdEnd)*std::clamp(float(elapsed)/outMs,0.0f,1.0f) : end;
}

// 事件通知（出征任务 FactionWorldEventMessage）原始关键帧，来自 cd_ui_hud_questmessage_knowledge_complete 序列。
// Authored event notification keys (expedition FactionWorldEventMessage) from the cd_ui_hud_questmessage_knowledge_complete sequence.
// [GameSeq] event-notification-tracks.json KnowledgeMessageBgGradation _opacity。
// [GameSeq] event-notification-tracks.json KnowledgeMessageBgGradation _opacity.
inline constexpr Key EventGradation[]{ {0.0f,0.0f,0},{780.0f,0.0f,0},{3240.0f,0.4f,0},{16200.0f,0.4f,0},{17820.0f,0.0f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageTitle _opacity。
// [GameSeq] event-notification-tracks.json KnowledgeMessageTitle _opacity.
inline constexpr Key EventTitleOpacity[]{ {0.0f,0.0f,0},{2100.0f,0.0f,0},{2880.0f,1.0f,0},{16200.0f,1.0f,0},{17820.0f,0.0f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageTitle _translate-x。
// [GameSeq] event-notification-tracks.json KnowledgeMessageTitle _translate-x.
inline constexpr Key EventTitleX[]{ {0.0f,-40.0f,0},{1020.0f,-40.0f,0},{3024.0f,6.986699f,0},{3360.0f,-8.066053f,0},{3515.0f,-7.753575f,0},{3830.0f,1.338970f,0},{4200.0f,-2.175907f,0},{4500.0f,-0.634972f,0},{4736.0f,-1.000000f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageText _opacity。
// [GameSeq] event-notification-tracks.json KnowledgeMessageText _opacity.
inline constexpr Key EventTextOpacity[]{ {0.0f,0.0f,0},{5760.0f,0.0f,0},{7200.0f,1.0f,0},{16200.0f,1.0f,0},{17820.0f,0.0f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageText _translate-y。
// [GameSeq] event-notification-tracks.json KnowledgeMessageText _translate-y.
inline constexpr Key EventTextY[]{ {0.0f,-12.0f,0},{5760.0f,-12.0f,0},{7200.0f,0.0f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageLine _width 与 _opacity。
// [GameSeq] event-notification-tracks.json KnowledgeMessageLine _width and _opacity.
inline constexpr Key EventTextLineWidth[]{ {0.0f,0.0f,0},{900.0f,0.0f,0},{2940.0f,200.0f,0},{16200.0f,200.0f,0},{17820.0f,0.0f,0} };
// [GameSeq] event-notification-tracks.json KnowledgeMessageLine _opacity。
// [GameSeq] event-notification-tracks.json KnowledgeMessageLine _opacity.
inline constexpr Key EventTextLineOpacity[]{ {0.0f,0.0f,0},{900.0f,0.0f,0},{2100.0f,0.3f,0},{16200.0f,0.2f,0},{17280.0f,0.0f,0} };
// 事件序列 17999 结束；正文在 7200 出现，多数轨道在 16200 开始退场。
// The event sequence ends at 17999; the body appears at 7200 and most tracks start leaving at 16200.
inline constexpr float EventPhaseInEnd = 7200.0f, EventPhaseHoldEnd = 16200.0f, EventPhaseEnd = 17820.0f;

// 水墨扩散参数直接取自游戏材质参数表，不另设比例与噪声强度。
// Ink spread parameters come straight from the game material parameter table; no extra ratio or noise strength is invented.
// [GameXML] uimaterialparameters.xml:35-56 UIMaterialNewInkEffectParameters。
// [GameXML] uimaterialparameters.xml:35-56 UIMaterialNewInkEffectParameters.
struct InkEffectParams {
    float ratio           = 0.0f;  // _newInkEffRatio 默认值
    float spreadProgress  = 0.5f;  // _inkSpreadProgress 默认值
    float centerRatio     = 2.5f;  // _inkSpreadCenterRatio 默认值
    float smoothnessArea  = 0.5f;  // _inkSmoothnessArea 默认值
    float noiseIntensity  = 0.2f;  // _inkNoiseIntensity 默认值
    float noiseTiling     = 1.0f;  // _inkNoiseTiling 默认值
    float noiseAnimSpeed  = 0.01f; // _inkNoiseAnimSpeed 默认值
    float edgeTiling      = 4.0f;  // _inkSpreadEdgeTiling 默认值
    float uvPosX          = 0.5f;  // _inkSpreadUVPos 默认值
    float uvPosY          = 0.5f;  // _inkSpreadUVPos 默认值
    float whRatioX        = 1.0f;  // _inkSpreadWHRatio 默认值
    float whRatioY        = 1.0f;  // _inkSpreadWHRatio 默认值
};

// 按参数计算扩散覆盖率：中心比决定扩散半径，噪声强度扰动边缘，平滑面积决定过渡带宽。
// Compute spread coverage from the parameters: the center ratio sets the radius, the noise strength perturbs the edge and the smoothness area sets the transition width.
// 这是按已解析参数重建的图层级覆盖率，不是像素级 HLSL 复刻。
// This is layer-level coverage rebuilt from the parsed parameters, not a pixel level HLSL reproduction.
inline float InkCoverage(float u, float v, float progress, const InkEffectParams& params, float noiseSample) {
    const float dx = (u - params.uvPosX) * params.whRatioX;
    const float dy = (v - params.uvPosY) * params.whRatioY;
    const float radius = params.centerRatio > 0.0f ? params.centerRatio : 1.0f;
    const float distance = std::sqrt(dx * dx + dy * dy) / radius;
    const float edge = distance + (noiseSample - 0.5f) * params.noiseIntensity * 0.5f;
    const float band = params.smoothnessArea > 0.001f ? params.smoothnessArea : 0.001f;
    return std::clamp((progress - edge) / band, 0.0f, 1.0f);
}

// 每个提示阶段把水墨进度从 0 推到 1，动画速度沿用 _inkNoiseAnimSpeed 的时间比例。
// Drive ink progress from 0 to 1 across each toast phase, keeping the authored animation speed ratio.
inline InkEffectParams EventInkParams(float phaseAlpha) {
    InkEffectParams params;
    params.spreadProgress = std::clamp(phaseAlpha, 0.0f, 1.0f);
    return params;
}
}
