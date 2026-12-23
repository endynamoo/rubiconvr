#pragma once

// Native stereo: the frame's lists put together at its Present, from their notes (nstereo/ListNotes.h): the transitions that put
// every resource back, the descriptor tables to resolve, and the ranges the scan reads. Pure (no Windows or D3D code):
// tests/ns_record_selftest.cpp holds it against MergeRanges, RestoreTransitions and the sorting of before.
//
// One of these is kept from frame to frame, so its memory is made once: a frame marks what it used with its number instead of
// clearing. Everything here grows with the scene, on the thread the game presents from.

#include <algorithm>
#include <bit>
#include <cstdint>
#include <utility>
#include <vector>

#include "nstereo/ListNotes.h"
#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

// A table to resolve: each handle and layout once.
struct TableUse {
    uint64_t gpu = 0;
    const TableLayout* layout = nullptr;
    uint32_t scene = 0;  // kFromScene if a list that bound it draws the scene, else 0
};

class FrameGather {
public:
    static constexpr uint64_t kMostRange = 64u << 10;  // a longer range is cut to this (MergeRanges' maxSize)

    void Begin() {
        ++frame_;
        transitions_.clear();
        tables_.clear();
        places_.clear();
    }

    // The lists the replay runs, in the order submitted. `binds`: for the right eye's constants too.
    void Add(const ListNotes& n, bool binds) {
        transitions_.insert(transitions_.end(), n.transitions.begin(), n.transitions.end());
        if (!binds) return;
        const uint32_t scene = n.scenePasses ? static_cast<uint32_t>(kFromScene) : 0u;
        for (const Range& b : n.binds) AddRange(b.va, b.size, b.kinds | scene);
        for (const TableBind& t : n.tables) AddTable(t, scene);
    }

    void AddRange(uint64_t va, uint64_t size, uint32_t kinds) {
        if (!va || !size) return;
        const uint32_t bytes = static_cast<uint32_t>(std::min(size, kMostRange));
        // Many descriptors name the same constants: one look at what came lately spares most of the sorting.
        Lately& l = lately_[Mix(va >> 4) >> (64 - kLatelyBits)];
        if (l.frame == frame_ && l.va == va && l.size >= bytes && !(kinds & ~l.kinds)) return;
        l = {va, bytes, l.frame == frame_ && l.va == va && l.size == bytes ? (l.kinds | kinds) : kinds, frame_};
        places_.push_back({va, bytes, kinds});
    }

    const std::vector<Transition>& Transitions() const { return transitions_; }
    const std::vector<TableUse>& Tables() const { return tables_; }
    size_t Ranges() const { return places_.size(); }

    // RestoreTransitions of the frame's transitions. Once a frame.
    const std::vector<Transition>& Restore() {
        Fit(&resources_, transitions_.size());
        order_.clear();
        for (const Transition& t : transitions_) {
            const size_t mask = resources_.size() - 1;
            for (size_t i = Mix((t.resource >> 4) ^ (static_cast<uint64_t>(t.subresource) << 40)) >> 20 & mask;; i = (i + 1) & mask) {
                Cell& c = resources_[i];
                if (c.frame != frame_) {
                    c = {t.resource, t.subresource, static_cast<uint32_t>(order_.size()), frame_};
                    order_.push_back({t.resource, t.subresource, t.after, t.before});  // from the last after to the first before
                    break;
                }
                if (c.key == t.resource && c.sub == t.subresource) {
                    order_[c.at].before = t.after;
                    break;
                }
            }
        }
        order_.erase(std::remove_if(order_.begin(), order_.end(), [](const Transition& t) { return t.before == t.after; }), order_.end());
        return order_;
    }

    // MergeRanges of everything added: sorted, overlapping and touching ones merged.
    void Merge(std::vector<Range>* out) {
        Sort();
        out->clear();
        for (const Place& p : places_) {
            if (!out->empty() && p.va <= out->back().va + out->back().size) {
                Range& last = out->back();
                last.size = std::max(last.va + last.size, p.va + p.size) - last.va;
                last.kinds |= p.kinds;
            } else {
                out->push_back({p.va, p.size, p.kinds});
            }
        }
    }

private:
    struct Place {
        uint64_t va;
        uint32_t size, kinds;
    };
    struct Lately {
        uint64_t va = 0;
        uint32_t size = 0, kinds = 0;
        uint64_t frame = 0;
    };
    struct Cell {
        uint64_t key = 0;
        uint32_t sub = 0, at = 0;
        uint64_t frame = 0;
    };
    struct TableCell {
        uint64_t gpu = 0;
        const TableLayout* layout = nullptr;
        uint64_t frame = 0;
        uint32_t at = 0;
    };
    static constexpr int kLatelyBits = 10;

    static uint64_t Mix(uint64_t v) { return v * 0x9E3779B97F4A7C15ull; }

    // Room for `n` more than half empty. New cells carry frame 0: never this frame's.
    template <typename C>
    static void Fit(std::vector<C>* cells, size_t n) {
        const size_t want = std::bit_ceil(std::max<size_t>(1024, n * 2 + 2));
        if (cells->size() < want) cells->assign(want, C{});
    }

    void AddTable(const TableBind& t, uint32_t scene) {
        if ((tables_.size() + 1) * 2 > cells_.size()) {  // grown: this frame's go in again
            cells_.assign(std::max<size_t>(4096, cells_.size() * 2), TableCell{});
            for (size_t k = 0; k < tables_.size(); ++k) *Find(tables_[k].gpu, tables_[k].layout) = {tables_[k].gpu, tables_[k].layout, frame_, static_cast<uint32_t>(k)};
        }
        TableCell* c = Find(t.gpu, t.layout);
        if (c->frame == frame_) {
            tables_[c->at].scene |= scene;
            return;
        }
        *c = {t.gpu, t.layout, frame_, static_cast<uint32_t>(tables_.size())};
        tables_.push_back({t.gpu, t.layout, scene});
    }
    // Its cell, or the free one it belongs in.
    TableCell* Find(uint64_t gpu, const TableLayout* layout) {
        const size_t mask = cells_.size() - 1;
        for (size_t i = Mix((gpu >> 4) ^ (reinterpret_cast<uintptr_t>(layout) << 20)) >> 24 & mask;; i = (i + 1) & mask) {
            TableCell& c = cells_[i];
            if (c.frame != frame_ || (c.gpu == gpu && c.layout == layout)) return &c;
        }
    }

    // By address: a radix sort, 11 bits at a time, over the bits in which the addresses differ (constants start at multiples
    // of 256, in buffers a few GB apart: three rounds).
    void Sort() {
        const size_t n = places_.size();
        if (n < 128) {
            std::sort(places_.begin(), places_.end(), [](const Place& a, const Place& b) { return a.va < b.va; });
            return;
        }
        uint64_t low = ~uint64_t{0}, differ = 0;
        for (const Place& p : places_) low = std::min(low, p.va);
        for (const Place& p : places_) differ |= p.va - low;
        if (!differ) return;
        const int from = std::countr_zero(differ), bits = 64 - std::countl_zero(differ) - from;
        constexpr int kDigit = 11;
        spare_.resize(n);
        for (int done = 0; done < bits; done += kDigit) {
            const int shift = from + done;
            uint32_t start[1u << kDigit] = {};
            for (const Place& p : places_) ++start[(p.va - low) >> shift & ((1u << kDigit) - 1)];
            uint32_t at = 0;
            for (uint32_t& s : start) at += std::exchange(s, at);
            for (const Place& p : places_) spare_[start[(p.va - low) >> shift & ((1u << kDigit) - 1)]++] = p;
            places_.swap(spare_);
        }
    }

    uint64_t frame_ = 0;
    std::vector<Transition> transitions_, order_;
    std::vector<TableUse> tables_;
    std::vector<Place> places_, spare_;
    std::vector<Cell> resources_;
    std::vector<TableCell> cells_;
    Lately lately_[1u << kLatelyBits] = {};
};

}  // namespace rv::nstereo
