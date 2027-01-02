// RSS of the browser-shaped cases: an empty isolate and realm, each extra realm, a heavy script, and the same after it goes idle.
#include "quanta/Embed.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>
#include <memory>
using namespace Quanta::Embed;
static long rss_kb() { std::ifstream f("/proc/self/status"); std::string l; while (std::getline(f, l)) if (l.rfind("VmRSS:", 0) == 0) return std::atol(l.c_str() + 6); return 0; }
int main(int argc, char** argv) {
    std::printf("start %ld\n", rss_kb());
    auto iso = Isolate::Create();
    auto r0 = iso->CreateRealm();
    std::printf("isolate+realm %ld\n", rss_kb());
    std::vector<std::unique_ptr<Realm>> more;
    for (int i = 0; i < 10; i++) more.push_back(iso->CreateRealm());
    std::printf("+10 realms %ld\n", rss_kb());
    for (int i = 0; i < 40; i++) more.push_back(iso->CreateRealm());
    std::printf("+50 realms %ld\n", rss_kb());
    more.clear(); iso->CollectGarbage(); iso->RunIdleWork();
    std::printf("realms dropped %ld\n", rss_kb());
    if (argc > 1) {
        std::ifstream f(argv[1]); std::stringstream ss; ss << f.rdbuf();
        auto page = iso->CreateRealm();
        auto res = page->Evaluate(ss.str(), argv[1]);
        std::printf("after script ok=%d %ld\n", res.ok ? 1 : 0, rss_kb());
        page->DropGlobalState(); page.reset();
        iso->CollectGarbage(); iso->CollectGarbage();
        { auto t0 = std::chrono::steady_clock::now(); iso->RunIdleWork(); std::printf("idle work %ld us\n", (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()); }
        std::printf("page left, collect+idle %ld\n", rss_kb());
        std::this_thread::sleep_for(std::chrono::seconds(4));
        iso->RunIdleWork();
        std::printf("after 4s idle %ld\n", rss_kb());
        std::fflush(stdout);
        if (argc > 2) std::this_thread::sleep_for(std::chrono::seconds(3));
    }
}
