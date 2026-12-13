// nr_probe: the graph build the runtime performs, on the command line.
//
// Why this exists: the runtime's arena-reuse layout probe runs *inside* the graph and stops before any GPU work.
// When it refuses, the runtime only knows `rc != 3` and throws "arena reuse: the layout probe did not finish" -
// the reason itself goes to stderr, which a game process does not have, and the probe mutes the [nr] sink too.
// This tool runs the same build with the same arguments, stops at the same place, and prints what it said.
//
//   nr_probe <tree> <width> <height> [small|silver]
//     tree   the folder that holds dlssnr-amd/ (the game's folder)
//   NR_ARCH=rdna3   build for RDNA3's network instead of RDNA4's (default)
#define NR_NO_MAIN
#include "../core/nr_graph.cpp"
#include "nr_native_plan.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: nr_probe <tree> <width> <height> [small|silver]\n");
        return 2;
    }
    const std::string tree = argv[1];
    const uint32_t w = uint32_t(std::atoi(argv[2])), h = uint32_t(std::atoi(argv[3]));
    const bool small = argc < 5 || std::strcmp(argv[4], "silver") != 0;

    nr::set_log_sink([](const char* line) { std::fprintf(stderr, "[nr] %s\n", line); });

    const std::string data = tree + "/dlssnr-amd", aco = data + "/aco";
    // The ACO network, configured the way the host configures it (nr_pe_config.cpp configure_network).
    if (std::filesystem::is_directory(aco + "/records") && std::filesystem::is_directory(aco + "/shaders")) {
        std::map<std::string, std::string> aliases;
        if (FILE* file = std::fopen((aco + "/shell-aliases.txt").c_str(), "r")) {
            char a[128], b[128];
            while (std::fscanf(file, "%127s %127s", a, b) == 2) aliases[a] = b;
            std::fclose(file);
        }
        nr::binary::configure(aco, {aco + "/shell", data + "/shaders", data + "/shaders/temporal"}, data + "/aco-cache",
                              std::move(aliases));
        std::fprintf(stderr, "nr_probe: ACO on (%s)\n", aco.c_str());
    } else {
        std::fprintf(stderr, "nr_probe: no ACO network under %s\n", aco.c_str());
    }

    const auto native = nr::make_native_plan(w, h, small ? nr::NetworkModel::SmallFp8 : nr::NetworkModel::SilverAardwold);
    std::istringstream plan_stream(native.text);
    std::vector<Step> plan = parse_plan(plan_stream);

    // The runtime's own argument vector (nr_runtime.cpp), for an installed tree with ACO on.
    std::vector<std::string> a = {
        "nr_probe", "--plan", "compiled native descriptor", "--unpacked", data + "/model", "--spv-dir", aco + "/shaders",
        "--host-boundary", "--reuse", "--source-width", std::to_string(w), "--source-height", std::to_string(h),
        "--accumulation", "fp32", "--pipeline-cache", data + "/pipeline.cache", "--lazy-images", "--model-pack",
        data + (small ? "/CC_SMALL_FP8.bin" : "/CC_SILVER_AARDWOLD.bin")};
    std::vector<char*> av;
    for (auto& s : a) av.push_back(s.data());

    NrSession session;
    std::string why;
    const bool rdna3 = std::getenv("NR_ARCH") && std::strcmp(std::getenv("NR_ARCH"), "rdna3") == 0;
    if (!session.ctx.set_arch(rdna3 ? nr::arch::GpuArch::rdna3 : nr::arch::GpuArch::rdna4, &why)) {
        std::fprintf(stderr, "nr_probe: %s\n", why.c_str());
        return 2;
    }
    // Exactly the probe the runtime runs before it allocates anything: same arguments, same stop.
    session.arena_probe = true;
    int rc = -1;
    try {
        rc = session.build(int(av.size()), av.data(), &plan);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "nr_probe: the build threw: %s\n", e.what());
        return 1;
    }
    if (rc != 3) {
        std::fprintf(stderr, "nr_probe: rc=%d at %ux%u - the layout probe did not finish; its refusal is above\n", rc, w, h);
        return 1;
    }
    std::fprintf(stderr, "nr_probe: rc=3 at %ux%u - arena %.1f MB over %zu values, %zu dispatches\n", w, h,
                 double(session.arena_values) / 1e6, session.arena_layout.size(), session.arena_disp_steps.size());
    return 0;
}
