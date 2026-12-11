// Plugin-loading helper process (see ScanOptions::probeExecutable).
//
// Started by the scanner as:  hem_vst3_probe --hem-vst3-probe <plugin> <result file>
// It loads that one plugin, writes what it found to the result file and
// exits. If the plugin crashes while loading, only this helper dies.

#include "vst/Vst3Scanner.hpp"

#include <cstdio>

int main(int argc, char** argv) {
    int exitCode = 0;
    if (hem::vst::runProbeIfRequested(argc, argv, exitCode)) return exitCode;
    std::fprintf(stderr,
                 "hem_vst3_probe is a helper for the HEM plugin scanner.\n"
                 "usage: hem_vst3_probe --hem-vst3-probe <plugin.vst3> <result file>\n");
    return 64;
}
