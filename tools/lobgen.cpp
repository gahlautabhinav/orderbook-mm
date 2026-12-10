// lobgen: writes the frozen synthetic feed (docs/benchmarks.md).
//   lobgen --profile narrow|wide [--seed N] [--n N] --out data/narrow
// -> data/narrow.itch (length-prefixed ITCH 5.0 frames), data/narrow.fv
//    (little-endian int64 fair value per message); prints stats as JSON.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include "lob/gen.hpp"

int main(int argc, char** argv) {
  lob::GenParams p;
  std::string out;
  bool seedGiven = false;
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string k = argv[i], v = argv[i + 1];
    if (k == "--profile") p.profile = v == "wide" ? lob::Profile::Wide : lob::Profile::Narrow;
    else if (k == "--seed") p.seed = std::stoull(v), seedGiven = true;
    else if (k == "--n") p.n = std::stoull(v);
    else if (k == "--out") out = v;
    else return std::fprintf(stderr, "unknown flag %s\n", k.c_str()), 2;
  }
  if (out.empty()) return std::fprintf(stderr, "usage: lobgen --profile narrow|wide [--seed N] [--n N] --out PREFIX\n"), 2;
  if (!seedGiven) p.seed = p.profile == lob::Profile::Narrow ? 42 : 43;  // frozen seeds

  auto g = lob::generate(p);
  std::ofstream(out + ".itch", std::ios::binary).write(reinterpret_cast<const char*>(g.bytes.data()), g.bytes.size());
  std::ofstream(out + ".fv", std::ios::binary)
      .write(reinterpret_cast<const char*>(g.fv.data()), g.fv.size() * sizeof(int64_t));

  const auto& m = g.realizedMix;
  std::printf(
      "{\"profile\": \"%s\", \"seed\": %llu, \"n\": %llu, \"bytes\": %zu, \"band_max\": %lld, \"max_live\": %llu, "
      "\"mix\": {\"add\": %llu, \"delete\": %llu, \"reduce\": %llu, \"replace\": %llu, \"market\": %llu, \"ioc\": %llu}}\n",
      p.profile == lob::Profile::Narrow ? "narrow" : "wide", (unsigned long long)p.seed, (unsigned long long)p.n,
      g.bytes.size(), (long long)lob::bandMax(p.profile), (unsigned long long)g.maxLive, (unsigned long long)m[0],
      (unsigned long long)m[1], (unsigned long long)m[2], (unsigned long long)m[3], (unsigned long long)m[4],
      (unsigned long long)m[5]);
}
