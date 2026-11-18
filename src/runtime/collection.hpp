// The live particles of one emitter (DESIGN.md, ParticleCollection).
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace pp
{

template <class T> class ParticleCollection
{
public:
    // Holds at most `max`, growing `grow_by` at a time.
    explicit ParticleCollection(size_t max, size_t grow_by = 256)
        : max_(max)
        , grow_by_(grow_by ? grow_by : 1)
    {
    }

    // A new particle, made from `args`, at the end; or nullptr when full.
    template <class... A> T *spawn(A &&...args)
    {
        if (items_.size() >= max_)
        {
            return nullptr;
        }
        if (items_.size() == items_.capacity())
        {
            items_.reserve(std::min(items_.capacity() + grow_by_, max_));
        }
        return &items_.emplace_back(std::forward<A>(args)...);
    }

    // Removes item i by moving the last one into its place.
    void kill(size_t i)
    {
        if (i + 1 != items_.size())
        {
            items_[i] = std::move(items_.back());
        }
        items_.pop_back();
    }

    bool full() const { return items_.size() >= max_; }
    void clear() { items_.clear(); }

    // A new maximum; past it, the last particles go.
    void set_max(size_t max)
    {
        max_ = max;
        if (items_.size() > max_)
        {
            items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(max_), items_.end());
        }
    }

    std::span<T>       items() { return items_; }
    std::span<const T> items() const { return items_; }
    size_t             size() const { return items_.size(); }
    size_t             capacity() const { return items_.capacity(); }
    size_t             max() const { return max_; }

private:
    std::vector<T> items_;
    size_t         max_, grow_by_;
};

} // namespace pp
