// lob_mmsim: runs the market maker over a lobgen feed and prints the PnL summary as JSON.
//   lob_mmsim --feed data/narrow [--strategy as|fixed] [--band-max 20000] [--out result.json]
#include <cstdio>
#include <fstream>
#include <string>

#include "lob/mm.hpp"

int main(int argc, char** argv) {
  std::string feed, out, strategy = "as";
  lob::Price band = 20'000;
  if (argc % 2 == 0) return std::fprintf(stderr, "every flag needs a value\n"), 2;
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string k = argv[i], v = argv[i + 1];
    if (k == "--feed") feed = v;
    else if (k == "--strategy") strategy = v;
    else if (k == "--band-max") band = std::stoll(v);
    else if (k == "--out") out = v;
    else return std::fprintf(stderr, "unknown flag %s\n", k.c_str()), 2;
  }
  if (feed.empty() || (strategy != "as" && strategy != "fixed"))
    return std::fprintf(stderr, "usage: lob_mmsim --feed PREFIX [--strategy as|fixed] [--band-max N] [--out FILE]\n"), 2;

  lob::MmParams p;
  p.strategy = strategy == "as" ? lob::Strategy::AvellanedaStoikov : lob::Strategy::FixedSpread;
  lob::MmResult r;
  lob::FeedFile f;
  try {
    f = lob::loadFeed(feed);
    r = lob::runMm(f.msgs, f.fv, band, p);
  } catch (const std::exception& e) {
    return std::fprintf(stderr, "lob_mmsim: %s\n", e.what()), 1;
  }

  int64_t maxAbsQ = 0;
  for (int64_t q : r.inventory) maxAbsQ = std::max(maxAbsQ, q < 0 ? -q : q);
  char buf[512];
  std::snprintf(buf, sizeof buf,
                "{\"feed\": \"%s\", \"strategy\": \"%s\", \"messages\": %zu, \"fills\": %zu, \"quotes_sent\": %llu, "
                "\"max_abs_inventory\": %lld, \"final_inventory\": %lld, \"total\": %lld, \"spread\": %lld, "
                "\"inventory_leg\": %lld, \"adverse\": %lld, \"residual_inventory\": %lld}\n",
                feed.c_str(), strategy.c_str(), f.msgs.size(), r.fills.size(), (unsigned long long)r.quotesSent,
                (long long)maxAbsQ, (long long)(r.inventory.empty() ? 0 : r.inventory.back()), (long long)r.total,
                (long long)r.spread, (long long)r.inventoryLeg, (long long)r.adverse, (long long)r.residualInventory);
  std::fputs(buf, stdout);
  if (!out.empty()) std::ofstream(out) << buf;
}
