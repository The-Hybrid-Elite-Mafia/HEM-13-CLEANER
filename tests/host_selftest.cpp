// =============================================================================
//  HEM plug-in rack self-test: the app's VST3 host, driven on a real plug-in.
//  usage: hem_host_selftest <plugin.vst3> <hem_vst3_probe executable>
//  Scans the given plug-in (in-process and through the helper process),
//  loads it into a 6-slot insert chain, runs a 1 kHz tone through it and
//  measures the level, then checks bypass and removal.
// =============================================================================
#include "vst/InsertChain.hpp"
#include "vst/Vst3Scanner.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {
int passes = 0, failures = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("[%s] %s%s%s\n", ok ? "PASS" : "FAIL", what.c_str(), detail.empty() ? "" : "  -- ", detail.c_str());
    (ok ? passes : failures)++;
}
std::string num(double v) { char b[48]; std::snprintf(b, sizeof b, "%.3f", v); return b; }
double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

// Runs `blocks` blocks of a 1 kHz sine through the chain; RMS in / out of the last block.
void run(hem::vst::InsertChain& chain, int blocks, double& inRms, double& outRms) {
    constexpr int n = 512;
    std::vector<float> l(n), r(n), dry(n);
    static double ph = 0;
    hem::vst::TransportInfo t;
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < n; ++i) {
            dry[static_cast<std::size_t>(i)] = 0.25f * static_cast<float>(std::sin(ph));
            ph += 2 * 3.14159265358979 * 1000.0 / 48000.0;
        }
        l = dry; r = dry;
        chain.process(l.data(), r.data(), n, t);
        // Measure over exactly 10 cycles (480 samples) so a plug-in's delay
        // shifting the tone does not change the reading.
        constexpr int m = 480;
        double si = 0, so = 0;
        for (int i = 0; i < m; ++i) { si += dry[static_cast<std::size_t>(i)] * dry[static_cast<std::size_t>(i)]; so += l[static_cast<std::size_t>(i)] * l[static_cast<std::size_t>(i)]; }
        inRms = std::sqrt(si / m); outRms = std::sqrt(so / m);
        t.samplePosition += n;
    }
}
} // namespace

int main(int argc, char** argv) {
    int code = 0;
    if (hem::vst::runProbeIfRequested(argc, argv, code)) return code;
    if (argc < 3) { std::fprintf(stderr, "usage: hem_host_selftest <plugin.vst3> <probe exe>\n"); return 2; }
    const std::filesystem::path plugin = argv[1], probe = argv[2];

    hem::vst::ScanOptions o;
    o.includeDefaultFolders = false;
    o.extraPaths = {plugin};
    const auto direct = hem::vst::scanVst3(o);
    const auto list = direct.plugins();
    check(!list.empty(), "scanner finds the plug-in (in this process)",
          list.empty() ? (direct.modules.empty() ? "no module" : direct.modules[0].error) : list[0].name + " by " + list[0].vendor);

    o.probeExecutable = probe;
    const auto viaHelper = hem::vst::scanVst3(o);
    check(viaHelper.plugins().size() == list.size() && !list.empty(), "scanner finds it through the crash-safe helper process",
          std::to_string(viaHelper.plugins().size()) + " class(es)");
    if (list.empty()) { std::printf("\nRESULT: %d passed, %d failed\n", passes, failures); return 1; }

    hem::vst::InsertChain chain;
    std::string err;
    check(chain.setProcessSetup({48000.0, 512, false}, err), "rack accepts 48 kHz / 512", err);
    double in = 0, out = 0;
    run(chain, 4, in, out);
    check(std::fabs(db(out) - db(in)) < 0.01, "empty rack passes audio untouched", num(db(out) - db(in)) + " dB");

    check(chain.load(2, list[0].modulePath, list[0].classUid, err), "load the plug-in into slot 3", err);
    check(chain.occupied(2) && chain.occupiedCount() == 1, "slot 3 shows the plug-in", chain.plugin(2) ? chain.plugin(2)->name() : "");
    run(chain, 60, in, out);
    check(out > 0.0 && std::fabs(db(out) - db(in)) < 0.5, "tone passes through the plug-in at default settings (unity within 0.5 dB)",
          "in " + num(db(in)) + " dBFS, out " + num(db(out)) + " dBFS");

    chain.setBypassed(2, true);
    run(chain, 20, in, out);
    check(chain.bypassed(2) && std::fabs(db(out) - db(in)) < 0.01, "BYPASS gives back the dry signal (level within 0.01 dB)", num(db(out) - db(in)) + " dB");
    chain.setBypassed(2, false);

    chain.remove(2);
    run(chain, 2, in, out);
    chain.idle();
    check(!chain.occupied(2) && chain.pendingRemovals() == 0, "REMOVE empties the slot and frees the plug-in");

    std::printf("\nRESULT: %d passed, %d failed\n", passes, failures);
    return failures == 0 ? 0 : 1;
}
