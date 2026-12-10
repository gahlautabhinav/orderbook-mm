#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace benchutil {

// --key value pairs -> map. Missing keys fall back to the defaults passed in.
inline std::map<std::string, std::string> args(int argc, char** argv, std::map<std::string, std::string> defs) {
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string k = argv[i];
    if (k.rfind("--", 0) != 0 || !defs.count(k.substr(2))) throw std::runtime_error("unknown flag " + k);
    defs[k.substr(2)] = argv[i + 1];
  }
  return defs;
}

inline std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot open " + path);
  return {std::istreambuf_iterator<char>(f), {}};
}

// q in [0, 1]; reorders v (nth_element).
template <class T>
T percentile(std::vector<T>& v, double q) {
  auto k = static_cast<std::size_t>(q * static_cast<double>(v.size() - 1));
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
  return v[k];
}

template <class T>
T median(std::vector<T> v) { return percentile(v, 0.5); }

template <class T>
std::string jsonArray(const std::vector<T>& v) {
  std::string s = "[";
  for (std::size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + std::to_string(v[i]);
  return s + "]";
}

inline void writeOut(const std::string& path, const std::string& json) {
  if (path == "-") return void(std::fputs(json.c_str(), stdout));
  std::ofstream(path) << json;
}

}  // namespace benchutil
