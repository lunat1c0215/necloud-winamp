#include "id3.h"

#include <windows.h>

#include <cstdint>
#include <vector>

namespace necloud {
namespace {

void AppendBe32(std::string* out, uint32_t value) {
  out->push_back(static_cast<char>((value >> 24) & 0xff));
  out->push_back(static_cast<char>((value >> 16) & 0xff));
  out->push_back(static_cast<char>((value >> 8) & 0xff));
  out->push_back(static_cast<char>(value & 0xff));
}

std::string Utf16TextFrame(const char* id, const std::string& text_utf8) {
  if (text_utf8.empty()) return std::string();
  int wide_len = MultiByteToWideChar(CP_UTF8, 0, text_utf8.data(),
                                     static_cast<int>(text_utf8.size()),
                                     nullptr, 0);
  std::wstring wide(static_cast<size_t>(wide_len > 0 ? wide_len : 0), L'\0');
  if (wide_len > 0) {
    MultiByteToWideChar(CP_UTF8, 0, text_utf8.data(),
                        static_cast<int>(text_utf8.size()), wide.data(),
                        wide_len);
  }

  std::string data;
  data.push_back(0x01);  // UTF-16 with BOM
  data.push_back(static_cast<char>(0xff));
  data.push_back(static_cast<char>(0xfe));
  for (wchar_t ch : wide) {
    uint16_t value = static_cast<uint16_t>(ch);
    data.push_back(static_cast<char>(value & 0xff));
    data.push_back(static_cast<char>((value >> 8) & 0xff));
  }

  std::string frame;
  frame.append(id, 4);
  AppendBe32(&frame, static_cast<uint32_t>(data.size()));
  frame.push_back(0);
  frame.push_back(0);
  frame += data;
  return frame;
}

std::string ApicFrame(const std::string& mime, const std::string& data) {
  if (mime.empty() || data.empty()) return std::string();
  std::string body;
  body.push_back(0x00);  // ISO-8859-1 for MIME and description
  body += mime;
  body.push_back(0x00);
  body.push_back(0x03);  // front cover
  body.push_back(0x00);  // empty description
  body += data;

  std::string frame;
  frame.append("APIC", 4);
  AppendBe32(&frame, static_cast<uint32_t>(body.size()));
  frame.push_back(0);
  frame.push_back(0);
  frame += body;
  return frame;
}

}  // namespace

std::string BuildId3Tag(const std::string& title_utf8,
                        const std::string& artist_utf8,
                        const std::string& album_utf8,
                        const std::string& cover_mime,
                        const std::string& cover_data,
                        int year, int track_number) {
  std::string body;
  body += Utf16TextFrame("TIT2", title_utf8);
  body += Utf16TextFrame("TPE1", artist_utf8);
  body += Utf16TextFrame("TALB", album_utf8);
  if (year > 0) body += Utf16TextFrame("TYER", std::to_string(year));
  if (track_number > 0) body += Utf16TextFrame("TRCK", std::to_string(track_number));
  body += ApicFrame(cover_mime, cover_data);

  std::string tag;
  tag.append("ID3", 3);
  tag.push_back(3);
  tag.push_back(0);
  tag.push_back(0);
  uint32_t size = static_cast<uint32_t>(body.size());
  tag.push_back(static_cast<char>((size >> 21) & 0x7f));
  tag.push_back(static_cast<char>((size >> 14) & 0x7f));
  tag.push_back(static_cast<char>((size >> 7) & 0x7f));
  tag.push_back(static_cast<char>(size & 0x7f));
  tag += body;
  return tag;
}

}  // namespace necloud
