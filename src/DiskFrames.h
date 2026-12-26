#pragma once

#include <memory>
#include <stdexcept>
#include <vector>

struct TasFrame;
struct FramePool;
struct FrameBlock;

// One bit per player. Index the three signals without keeping physics frames in RAM.
struct FrameActivity {
    unsigned char motion{};
    unsigned char input{};
    unsigned char touch{};

    void include(FrameActivity other) {
        motion |= other.motion;
        input |= other.input;
        touch |= other.touch;
    }
};

struct StorageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A timeline owns ranges of disk blocks. Only the index is resident.
// Reads return values so remapping never invalidates a caller's frame.
class DiskFrames {
public:
    std::size_t size() const { return ranges_.empty() ? 0 : ranges_.back().end; }
    bool empty() const { return ranges_.empty(); }
    void clear() { ranges_.clear(); pool_.reset(); }
    void push_back(const TasFrame& frame);
    TasFrame operator[](std::size_t index) const;
    FrameActivity activity(std::size_t first, std::size_t end) const;
    DiskFrames newTake();
    void exchange(std::size_t start, std::size_t count, DiskFrames& other);
    std::size_t storageBytes() const;
    std::size_t reservedBytes() const;

private:
    struct Range {
        std::shared_ptr<FrameBlock> block;
        std::size_t offset;
        std::size_t end;
    };
    std::shared_ptr<FramePool> pool_;
    std::vector<Range> ranges_;
    void appendRange(const DiskFrames& source, std::size_t start, std::size_t end);
};
