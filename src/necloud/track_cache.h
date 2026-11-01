#pragma once

#include <string>

namespace necloud {
namespace tracks {

// 整曲缓存：<songId>_<level>.bin，原始音频（不含我们注入的 ID3）。
// 淘汰策略是「按最后访问时间的栈」：每次 LookupPath 命中都会刷新 mtime，
// 于是常听的曲子被顶到上面，容量超限时先删最久没被播放的。
std::wstring Directory();

std::wstring PartPath(long long song_id, const std::string& level);
std::wstring FinalPath(long long song_id, const std::string& level);

// 命中则刷新 mtime（= 顶到栈顶）并返回最终路径；未命中返回空串。
std::wstring LookupPath(long long song_id, const std::string& level);

// 未完成的 .part：只有已写入字节数达到 min_bytes 才返回。
struct Partial {
  std::wstring path;
  unsigned long long bytes = 0;
};
bool LookupPartial(long long song_id, const std::string& level,
                   unsigned long long min_bytes, Partial* out);

// 播放端接管了 .part 之后通知下载端停止，避免尾部被下载两遍。
void RequestCancel(long long song_id, const std::string& level);
bool IsCancelled(long long song_id, const std::string& level);
void ClearCancel(long long song_id, const std::string& level);

unsigned long long FileSize(const std::wstring& path);

// .part 下载完成后原子改名；失败返回 false。
bool Commit(const std::wstring& part, const std::wstring& final_path);

// 按 prefetch_cache_mb 淘汰，min_interval_ms=0 表示强制执行。
void Prune(unsigned long long min_interval_ms);

// 清掉超过 6 小时的 .part 残留。
void CleanStaleParts();

}  // namespace tracks
}  // namespace necloud
