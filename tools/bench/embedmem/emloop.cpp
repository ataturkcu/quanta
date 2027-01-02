// Pages run, left and trimmed in turn, with a realm that stays alive across them and keeps state; the checksums must not change.
#include "quanta/Embed.h"
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace Quanta::Embed;
int main(int argc, char** argv) {
    auto iso = Isolate::Create();
    auto keep = iso->CreateRealm();
    keep->Evaluate("var kept = []; for (var i = 0; i < 20000; i++) kept.push({i: i, s: 'k' + i});");
    std::ifstream f(argv[1]); std::stringstream ss; ss << f.rdbuf();
    int n = argc > 2 ? std::atoi(argv[2]) : 6;
    for (int round = 0; round < n; round++) {
        auto page = iso->CreateRealm();
        page->Evaluate(ss.str(), argv[1]);
        page->DropGlobalState(); page.reset();
        iso->RunIdleWork();
        keep->Evaluate("for (var j = 0; j < 5000; j++) kept[j * 3 % 20000] = {i: j, s: 'r' + j}; var sum = 0; for (var x of kept) sum += x.i + x.s.length;");
        iso->RunIdleWork();
        iso->CollectGarbage();
        iso->RunIdleWork();
    }
    keep->Evaluate("console.log('kept', sum, kept.length)");
}
