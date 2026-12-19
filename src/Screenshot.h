// =============================================================================
// Screenshot.h
//   読み戻した画面のピクセルを PNG ファイルに保存する (WIC を使用)。
// =============================================================================
#pragma once

#include <cstdint>
#include <string>

// pixels: RGBA 各 8bit のピクセル列。rowPitch は 1 行あたりのバイト数 (パディングを含む)。
// 失敗した場合は std::runtime_error を投げる。COM は呼び出し側で初期化しておくこと。
void SavePngRgba8(const std::wstring& path, uint32_t width, uint32_t height, uint32_t rowPitch, const uint8_t* pixels);
