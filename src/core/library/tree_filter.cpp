// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/tree_filter.h>

#include <flipsid/library/search.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace flipsid::library {
namespace {

using Clock = std::chrono::steady_clock;
using TextField = LibraryIndex::TextField;

constexpr std::uint32_t cancelCheckInterval = 1024;

struct Term {
    std::string_view text;
    std::size_t pivot = 0; // its rarest byte in the index's text, looked for first
};

std::vector<Term> makeTerms(const LibraryIndex& index, const std::vector<std::string>& words)
{
    std::vector<Term> terms;
    terms.reserve(words.size());
    const auto& counts = index.byteCounts();
    for (const std::string& word : words) {
        if (word.empty()) {
            continue; // matches anything
        }
        Term term{word, 0};
        for (std::size_t i = 1; i < word.size(); ++i) {
            if (counts[static_cast<unsigned char>(word[i])] <
                counts[static_cast<unsigned char>(word[term.pivot])]) {
                term.pivot = i;
            }
        }
        terms.push_back(term);
    }
    // The rarest terms first: most tunes fail on them, before the common ones are looked for.
    std::sort(terms.begin(), terms.end(), [&counts](const Term& a, const Term& b) {
        return counts[static_cast<unsigned char>(a.text[a.pivot])] <
               counts[static_cast<unsigned char>(b.text[b.pivot])];
    });
    return terms;
}

bool contains(const char* begin, const char* end, const Term& term)
{
    const std::size_t size = term.text.size();
    if (static_cast<std::size_t>(end - begin) < size) {
        return false;
    }
    const char pivot = term.text[term.pivot];
    const char* p = begin + term.pivot;
    const char* last = end - (size - term.pivot);
    while (p <= last) {
        p = static_cast<const char*>(std::memchr(p, pivot, static_cast<std::size_t>(last - p) + 1));
        if (p == nullptr) {
            return false;
        }
        if (std::memcmp(p - term.pivot, term.text.data(), size) == 0) {
            return true;
        }
        ++p;
    }
    return false;
}

// The names: title, author, released and path, next to each other in the search text.
// Fields end in '\x01', which folded words never contain, so no term spans two of them.
bool namesMatch(const LibraryIndex& index, std::uint32_t tune, const std::vector<Term>& terms)
{
    const auto& bounds = index.textBounds(tune);
    const char* text = index.searchText().data();
    const char* begin = text + bounds[static_cast<std::size_t>(TextField::Title)];
    const char* end = text + bounds[static_cast<std::size_t>(TextField::Stil)];
    return std::all_of(terms.begin(), terms.end(),
                       [&](const Term& term) { return contains(begin, end, term); });
}

// Whether every tune matching `terms` also matches `previous`: each earlier word is part
// of one of the new ones (a word typed further, or a word added).
bool refines(const std::vector<std::string>& terms, const std::vector<std::string>& previous)
{
    return std::all_of(previous.begin(), previous.end(), [&terms](const std::string& old) {
        return std::any_of(terms.begin(), terms.end(), [&old](const std::string& term) {
            return term.find(old) != std::string::npos;
        });
    });
}

} // namespace

std::uint32_t TreeFilterResult::countIn(std::uint32_t begin, std::uint32_t end) const
{
    const auto first = std::lower_bound(tunes.begin(), tunes.end(), begin);
    const auto last = std::lower_bound(first, tunes.end(), end);
    return static_cast<std::uint32_t>(last - first);
}

bool treeFilterMatches(const LibraryIndex& index, std::uint32_t tune,
                       const std::vector<std::string>& terms)
{
    return namesMatch(index, tune, makeTerms(index, terms));
}

TreeFilterResult filterTree(std::shared_ptr<const LibraryIndex> index, std::string_view text,
                            const TreeFilterResult* previous, const std::atomic<bool>* cancel)
{
    const auto start = Clock::now();
    TreeFilterResult result;
    result.index = std::move(index);
    result.text = std::string(text);
    result.terms = searchTerms(text);
    if (result.index == nullptr || result.terms.empty()) {
        return result;
    }
    const LibraryIndex& idx = *result.index;
    const std::vector<Term> terms = makeTerms(idx, result.terms);
    const auto stopped = [cancel](std::uint32_t n) {
        return n % cancelCheckInterval == 0 && cancel != nullptr &&
               cancel->load(std::memory_order_relaxed);
    };

    if (previous != nullptr && previous->index == result.index && !previous->cancelled &&
        !previous->terms.empty() && refines(result.terms, previous->terms)) {
        result.narrowed = true;
        std::uint32_t n = 0;
        for (const std::uint32_t tune : previous->tunes) {
            if (stopped(n++)) {
                result.cancelled = true;
                break;
            }
            if (namesMatch(idx, tune, terms)) {
                result.tunes.push_back(tune);
            }
        }
    } else {
        const auto count = static_cast<std::uint32_t>(idx.size());
        for (std::uint32_t tune = 0; tune < count; ++tune) {
            if (stopped(tune)) {
                result.cancelled = true;
                break;
            }
            if (namesMatch(idx, tune, terms)) {
                result.tunes.push_back(tune);
            }
        }
    }
    result.seconds = std::chrono::duration<double>(Clock::now() - start).count();
    return result;
}

TreeFilterWorker::TreeFilterWorker(std::function<void()> onDone) : onDone_(std::move(onDone)) {}

TreeFilterWorker::~TreeFilterWorker()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        cancel_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void TreeFilterWorker::submit(std::shared_ptr<const LibraryIndex> index, std::string text)
{
    {
        std::lock_guard lock(mutex_);
        ++submitted_;
        pending_ = Job{std::move(index), std::move(text)};
        cancel_ = true;
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { run(); });
        }
    }
    wake_.notify_one();
}

std::shared_ptr<const TreeFilterResult> TreeFilterWorker::result() const
{
    std::lock_guard lock(mutex_);
    return result_;
}

void TreeFilterWorker::clear()
{
    {
        std::lock_guard lock(mutex_);
        ++submitted_;
        pending_.reset();
        cancel_ = true;
        result_.reset();
        forget_ = thread_.joinable();
    }
    wake_.notify_one();
}

bool TreeFilterWorker::busy() const
{
    std::lock_guard lock(mutex_);
    return pending_.has_value() || running_;
}

void TreeFilterWorker::run()
{
    // The last finished result, which the next text may narrow; this thread's alone.
    std::shared_ptr<const TreeFilterResult> last;
    for (;;) {
        std::optional<Job> job;
        std::uint64_t serial = 0;
        bool forget = false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || forget_ || pending_.has_value(); });
            if (stopping_) {
                return;
            }
            forget = forget_;
            forget_ = false;
            if (pending_) {
                job = std::move(pending_);
                pending_.reset();
                serial = submitted_;
                cancel_ = false;
                running_ = true;
            }
        }
        // Outside the lock: freeing an index takes a while.
        if (forget || (job && last != nullptr && last->index != job->index)) {
            last.reset();
        }
        if (!job) {
            continue;
        }
        const TreeFilterResult* previous = last.get();
        auto result = std::make_shared<const TreeFilterResult>(
            filterTree(std::move(job->index), job->text, previous, &cancel_));
        bool published = false;
        {
            std::lock_guard lock(mutex_);
            running_ = false;
            if (!result->cancelled && serial == submitted_) {
                result_ = result;
                published = true;
            }
        }
        if (!result->cancelled) {
            last = std::move(result);
        }
        if (published && onDone_) {
            onDone_();
        }
    }
}

} // namespace flipsid::library
