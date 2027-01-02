#include <cstdio>
#include <cstdlib>
#include "quanta/parser/ScriptUnit.h"
#include "quanta/core/gc/Collector.h"
#include "quanta/core/gc/Heap.h"
#include "quanta/core/vm/Bytecode.h"
#include "quanta/core/engine/Realm.h"
#include "quanta/parser/Parser.h"
#include "quanta/lexer/Lexer.h"

#include "quanta/parser/AST.h"

namespace Quanta {

constinit thread_local ScriptUnit* ScriptUnit::building_ = nullptr;

namespace {
// The units mark_collectable registered, on the thread that made them (a unit is made and collected on its heap's thread).
std::vector<ScriptUnit*>& collectable_units() {
    static thread_local std::vector<ScriptUnit*> units;
    return units;
}
thread_local size_t g_collectable_bytes = 0;
// How many times over the ordinary share has to pile up before the units ask for a major: doubled (up to 64) each time a collection of them frees
// under a quarter of them, back to 1 when it frees more. A program that evals code and keeps every function it made (Octane's CodeLoad keeps all its
// closures in globals) was given a major every 32 MB of eval'd text that found nothing to free, six of them in a run that otherwise had none: 4% slower.
thread_local size_t g_collect_backoff = 1;
}

ScriptUnit::~ScriptUnit() {
    if (collect_index_ >= 0) {
        auto& units = collectable_units();
        const size_t i = static_cast<size_t>(collect_index_);
        if (i < units.size() && units[i] == this) {
            units[i] = units.back();
            units[i]->collect_index_ = static_cast<int32_t>(i);
            units.pop_back();
        }
    }
}

void ScriptUnit::mark_collectable(size_t approx_bytes) {
    if (collect_index_ >= 0) return;
    auto& units = collectable_units();
    collect_index_ = static_cast<int32_t>(units.size());
    units.push_back(this);
    g_collectable_bytes += approx_bytes;
    // (Asked for once each time another share has piled up: the collector decides it is a major, see Collector::safepoint_slow.)
    static thread_local size_t next_request = 0;
    const size_t share = std::max<size_t>(size_t(32) << 20, Heap::live_after_major() / 2);
    const size_t pending = collectable_bytes_pending();
    if (next_request < share || pending < share) next_request = share;
    if (pending >= next_request) {
        next_request = pending + share;
        Heap::request_gc();
    }
}

size_t ScriptUnit::collectable_bytes_pending() { return g_collectable_bytes / g_collect_backoff; }

size_t ScriptUnit::collect_dead_units() {
    g_collectable_bytes = 0;
    auto& units = collectable_units();
    if (units.empty()) return 0;
    static const bool off = [] { const char* e = std::getenv("QUANTA_KEEP_EVAL_UNITS"); return e && e[0] == '1'; }();
    if (off) return 0;
    std::vector<ScriptUnit*> dead;
    static const bool prof = [] { const char* e = std::getenv("QUANTA_GC_PROFILE"); return e && e[0] == '1'; }();
    size_t why_pinned = 0, why_refs = 0, why_unit = 0;
    std::unordered_map<const FunctionExecutable*, uint32_t> internal;
    std::vector<const FunctionExecutable*> work;
    for (ScriptUnit* u : units) {
        if (u->ref_count_ == 0) continue;
        internal.clear();
        work.clear();
        auto add = [&](const FunctionExecutable* e) {
            if (!e) return;
            auto [it, fresh] = internal.try_emplace(e, 0);
            it->second++;
            if (fresh) work.push_back(e);
        };
        for (const auto& kv : u->executables_) add(kv.second.get());
        for (const auto& kv : u->ctor_executables_) add(kv.second.get());
        // The executables' own chunks make closures of the unit's inner literals: each template is a reference from inside.
        for (size_t i = 0; i < work.size(); i++) {
            const FunctionExecutable* e = work[i];
            for (const BytecodeChunk* c : {e->bytecode_chunk.get(), e->suspendable_chunk.get()}) {
                if (!c || !c->closures) continue;
                for (const ClosureTemplate& t : *c->closures) add(t.executable.get());
            }
        }
        uint32_t own = 0;
        bool held = false;
        for (const auto& [e, n] : internal) {
            if (e->pinned() || e->ref_count() != n) { held = true; (e->pinned() ? why_pinned : why_refs)++; break; }
            if (e->script_unit() == u) own++;
        }
        if (!held && u->ref_count_ == own) dead.push_back(u);
        else if (!held) why_unit++;
    }
    if (dead.size() * 4 < units.size()) g_collect_backoff = std::min<size_t>(g_collect_backoff * 2, 64);
    else g_collect_backoff = 1;
    if (prof) std::fprintf(stderr, "[gc-prof] eval units=%zu dead=%zu kept: pinned=%zu refs=%zu unit=%zu backoff=%zu\n", units.size(), dead.size(), why_pinned, why_refs, why_unit, g_collect_backoff);
    // (Each kept by a reference while the caches go, so that a unit is deleted here, last, whatever order its executables go in.)
    std::vector<ExecutableRef<ScriptUnit>> holds;
    holds.reserve(dead.size());
    for (ScriptUnit* u : dead) holds.emplace_back(u);
    size_t freed = 0;
    for (ScriptUnit* u : dead) {
        auto exes = std::move(u->executables_);
        auto ctors = std::move(u->ctor_executables_);
        u->executables_.clear();
        u->ctor_executables_.clear();
        exes.clear();
        ctors.clear();
        freed++;
    }
    holds.clear();
    return freed;
}

ExecutableRef<ScriptUnit> ScriptUnit::create(std::unique_ptr<ASTNode> root) {
    auto* unit = new ScriptUnit();
    ExecutableRef<ScriptUnit> ref(unit);
    unit->root_ = std::move(root);
    return ref;
}

ASTNode* ScriptUnit::shared_body_at(uint32_t start) {
    std::lock_guard<std::mutex> lock(shared_bodies_mu_);
    auto it = shared_bodies_.find(start);
    return it == shared_bodies_.end() ? nullptr : it->second.get();
}

ASTNode* ScriptUnit::keep_shared_body(uint32_t start, std::unique_ptr<ASTNode> body) {
    std::lock_guard<std::mutex> lock(shared_bodies_mu_);
    auto& slot = shared_bodies_[start];
    if (!slot) {
        slot = std::move(body);
        kept_bodies_.insert(slot.get());
    }
    return slot.get();
}

bool ScriptUnit::keeps_body(const ASTNode* body) {
    std::lock_guard<std::mutex> lock(shared_bodies_mu_);
    return body && kept_bodies_.count(body) != 0;
}

ScriptUnit::ChunkDonor::~ChunkDonor() {
    if (chunk) Collector::pop_value_array(&chunk->constants);
}

const ScriptUnit::ChunkDonor* ScriptUnit::chunk_donor(const ASTNode* body) {
    std::lock_guard<std::mutex> lock(shared_bodies_mu_);
    auto it = chunk_donors_.find(body);
    return it == chunk_donors_.end() ? nullptr : &it->second;
}

void ScriptUnit::set_chunk_donor(const ASTNode* body, ChunkDonor donor) {
    if (!donor.chunk) return;
    std::lock_guard<std::mutex> lock(shared_bodies_mu_);
    if (chunk_donors_.count(body)) return;
    Collector::push_value_array(&donor.chunk->constants);
    chunk_donors_.emplace(body, std::move(donor));
}

void ScriptUnit::set_root(std::unique_ptr<ASTNode> root) {
    root_ = std::move(root);
}

std::unique_ptr<ASTNode> ScriptUnit::parse_body_from_source(const Position& start,
                                                            uint32_t end_offset, bool strict,
                                                            bool is_generator, bool is_async,
                                                            bool concise) {
    if (!source_ || end_offset <= start.offset || end_offset > source_->size()) return nullptr;
    Lexer::LexerOptions opts;
    opts.strict_mode = strict;
    opts.reparsing_accepted_source = true;
    // Pumped as the parse asks for it rather than laid out first: a body read
    // back can be most of a file, and the whole token run was peak memory paid
    // to hand back a tree.
    TokenSequence toks = Lexer::stream_range(source_, start, end_offset, opts);
    if (toks.lexed_count() <= 1 && toks.size() != SIZE_MAX) return nullptr;
    Parser parser(std::move(toks));
    parser.set_source(source_);
    BuildScope scope(this);
    return concise ? parser.parse_concise_body_at(0, strict, is_generator, is_async)
                   : parser.parse_body_at(0, strict, is_generator, is_async);
}

std::unique_ptr<ASTNode> ScriptUnit::parse_expression_from_source(
    std::shared_ptr<const std::string> source, const Position& start,
    uint32_t end_offset, bool strict, bool in_derived_constructor) {
    if (!source || end_offset <= start.offset || end_offset > source->size()) return nullptr;
    Lexer::LexerOptions opts;
    opts.strict_mode = strict;
    opts.reparsing_accepted_source = true;
    TokenSequence toks = Lexer::stream_range(source, start, end_offset, opts);
    // parse_body_from_source's own guard above uses `<= 1`, correct for a
    // function body (never fewer than the `{`/`}` pair) -- an expression's
    // minimum is exactly ONE token (a bare identifier or literal), so only
    // a truly empty lex is a broken range here.
    if (toks.lexed_count() == 0 && toks.size() != SIZE_MAX) return nullptr;
    Parser parser(std::move(toks));
    parser.set_source(std::move(source));
    return parser.parse_expression_at(0, strict, in_derived_constructor);
}


}  // namespace Quanta
