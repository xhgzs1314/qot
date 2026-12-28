// 内容寻址用的 SHA-256（缓存 key 单一实现；与 Python hashlib.sha256 同口径）。
#pragma once

#include <string>

namespace qotc {

class Sha256 {
  public:
    Sha256();
    void update(const void* data, size_t len);
    void update(const std::string& s) { update(s.data(), s.size()); }
    std::string hexDigest();  // 收尾并返回 64 位小写 hex

  private:
    void block(const unsigned char* p);
    unsigned int h_[8];
    unsigned long long bits_ = 0;
    unsigned char buf_[64];
    size_t bufLen_ = 0;
    bool done_ = false;
};

std::string sha256Hex(const std::string& data);
std::string sha256File(const std::string& path);  // 读不到返回空串

}  // namespace qotc
