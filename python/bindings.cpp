// lobpy: thin Python bindings for the notebook. No book internals are exposed.
//   lobpy.generate(profile, seed, n, out_prefix, informed=0.10) -> dict
//   lobpy.run_mm(feed_prefix, params: dict) -> dict of numpy arrays and ints
#include <pybind11/numpy.h>
#include <pybind11/pybind11.h>

#include <fstream>
#include <string>

#include "lob/gen.hpp"
#include "lob/mm.hpp"

namespace py = pybind11;
using namespace lob;

namespace {

template <class T>
py::array_t<T> toNumpy(const std::vector<T>& v) {
  py::array_t<T> a(v.size());
  std::copy(v.begin(), v.end(), a.mutable_data());
  return a;
}

py::dict generatePy(const std::string& profile, uint64_t seed, uint64_t n, const std::string& out, double informed) {
  if (profile != "narrow" && profile != "wide") throw py::value_error("profile must be 'narrow' or 'wide'");
  if (!(informed >= 0.0 && informed <= 1.0)) throw py::value_error("informed must be in [0, 1]");
  GenParams p{profile == "wide" ? Profile::Wide : Profile::Narrow, seed, n, informed};
  const GenOutput g = lob::generate(p);
  auto write = [](const std::string& path, const void* data, std::size_t n) {
    std::ofstream f(path, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
    if (!f) throw std::runtime_error("cannot write " + path);
  };
  write(out + ".itch", g.bytes.data(), g.bytes.size());
  write(out + ".fv", g.fv.data(), g.fv.size() * sizeof(int64_t));
  py::dict mix;
  const char* names[] = {"add", "delete", "reduce", "replace", "market", "ioc"};
  for (int i = 0; i < 6; ++i) mix[names[i]] = g.realizedMix[i];
  py::dict d;
  d["mix"] = mix;
  d["max_live"] = g.maxLive;
  d["band_max"] = bandMax(p.profile);
  d["bytes"] = g.bytes.size();
  return d;
}

MmParams parseParams(const py::dict& d) {
  MmParams p;
  for (auto [key, value] : d) {
    const std::string k = py::str(key);
    try {
    if (k == "strategy") {
      const std::string s = py::str(value);
      if (s == "as") p.strategy = Strategy::AvellanedaStoikov;
      else if (s == "fixed") p.strategy = Strategy::FixedSpread;
      else throw py::value_error("strategy must be 'as' or 'fixed'");
    } else if (k == "gamma") p.gamma = value.cast<double>();
    else if (k == "k") p.k = value.cast<double>();
    else if (k == "vol_window") p.volWindow = value.cast<uint32_t>();
    else if (k == "tau") p.tau = value.cast<double>();
    else if (k == "quote_size") p.quoteSize = value.cast<Qty>();
    else if (k == "qmax") p.qmax = value.cast<int64_t>();
    else if (k == "fixed_half_spread") p.fixedHalfSpread = value.cast<int64_t>();
    else if (k == "markout_h") p.markoutH = value.cast<uint32_t>();
    else if (k == "band_max") continue;  // read by run_mm
    else throw py::value_error("unknown param '" + k + "'");
    } catch (const py::cast_error&) {
      throw py::value_error("bad value for param '" + k + "'");
    }
  }
  return p;
}

py::dict runMmPy(const std::string& feed, const py::dict& params) {
  const MmParams p = parseParams(params);
  const Price band = params.contains("band_max") ? params["band_max"].cast<Price>() : 20'000;
  const FeedFile f = loadFeed(feed);
  MmResult r;
  {
    py::gil_scoped_release release;
    r = runMm(f.msgs, f.fv, band, p);
  }
  std::vector<uint64_t> seq;
  std::vector<int8_t> side;
  std::vector<int64_t> px, qty;
  for (const Fill& x : r.fills) {
    seq.push_back(x.seq);
    side.push_back(x.side == Side::Buy ? 1 : -1);
    px.push_back(x.px);
    qty.push_back(x.qty);
  }
  py::dict d;
  d["inventory"] = toNumpy(r.inventory);
  d["fv"] = toNumpy(r.fv);
  d["ex_mm_mid2"] = toNumpy(r.exMmMid2);  // 2 x mid, half-ticks: exact integers
  d["fill_seq"] = toNumpy(seq);
  d["fill_side"] = toNumpy(side);  // +1 MM bought, -1 MM sold
  d["fill_px"] = toNumpy(px);
  d["fill_qty"] = toNumpy(qty);
  d["total"] = r.total;
  d["spread"] = r.spread;
  d["inventory_leg"] = r.inventoryLeg;
  d["adverse"] = r.adverse;
  d["residual_inventory"] = r.residualInventory;
  d["quotes_sent"] = r.quotesSent;
  return d;
}

}  // namespace

PYBIND11_MODULE(lobpy, m) {
#if PYBIND11_VERSION_MAJOR == 2 && PYBIND11_VERSION_MINOR < 12
  // pybind11 < 2.12 predates NumPy 2: arrays it creates come back with stride 0 (every
  // element reads as the first). Refuse to load rather than return wrong data.
  const std::string npVersion = py::str(py::module_::import("numpy").attr("__version__"));
  if (npVersion.rfind("1.", 0) != 0)
    throw py::import_error("lobpy was built with pybind11 < 2.12, which needs numpy < 2 (found " + npVersion + ")");
#endif
  m.doc() = "orderbook-mm: synthetic feed generator and market-making simulator";
  m.def("generate", &generatePy, py::arg("profile"), py::arg("seed"), py::arg("n"), py::arg("out_prefix"),
        py::arg("informed") = 0.10, "Write <out_prefix>.itch and .fv; return the realized mix and max live orders.");
  m.def("run_mm", &runMmPy, py::arg("feed_prefix"), py::arg("params") = py::dict(),
        "Run the market maker over a feed. Unknown param keys raise ValueError.");
}
