#pragma once
namespace cmm {
// 当前呈现线程仅有原生图层时，不创建或合成空白菜单纹理。
// Skip blank menu textures when this presentation thread only has native layers.
inline thread_local bool nativeOnlyFrame = false;
// 只有紧凑性能面板时，原生队列可直接画入交换链。
// With only the compact performance panel, the native queue can draw straight into the swap chain.
inline thread_local bool nativeHudOnlyFrame = false;
}
