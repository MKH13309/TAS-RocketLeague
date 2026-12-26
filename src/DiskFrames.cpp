#include "Model.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstring>
#include <filesystem>
#include <type_traits>

namespace {
constexpr std::size_t blockBytes = 64 * 1024;
constexpr std::size_t blocksPerFile = 64;
constexpr std::size_t fileBytes = blockBytes * blocksPerFile;
constexpr std::size_t framesPerBlock = blockBytes / sizeof(TasFrame);
static_assert(std::is_trivially_copyable_v<TasFrame> && framesPerBlock > 0);

float squared(const VectorState& v) {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}

FrameActivity classify(const TasFrame& frame) {
    FrameActivity result;
    result.touch = static_cast<unsigned char>(frame.ballTouchPlayers);
    for (std::size_t i = 0; i < maxTasPlayers; ++i) {
        const auto bit = static_cast<unsigned char>(1U << i);
        const auto& body = frame.players[i].car.rigidBody;
        // Ignore small suspension and stick jitter while parked.
        if (squared(body.velocity) > 25.f || squared(body.angularVelocity) > 0.0025f)
            result.motion |= bit;
        const auto& in = frame.players[i].input;
        if (in.jump || in.jumped || in.handbrake || in.activateBoost || in.holdingBoost ||
            std::abs(in.throttle) > .05f || std::abs(in.steer) > .05f ||
            std::abs(in.pitch) > .05f || std::abs(in.yaw) > .05f || std::abs(in.roll) > .05f ||
            std::abs(in.dodgeForward) > .05f || std::abs(in.dodgeStrafe) > .05f)
            result.input |= bit;
    }
    return result;
}

struct Chunk {
    HANDLE mapping{};
    std::bitset<blocksPerFile> used;

    Chunk() {
        std::error_code ec;
        const auto dir = std::filesystem::temp_directory_path(ec);
        if (ec) throw StorageError("Cannot access the Windows temp folder");
        ULARGE_INTEGER available{};
        if (!GetDiskFreeSpaceExW(dir.c_str(), &available, nullptr, nullptr) ||
            available.QuadPart < fileBytes + 256ULL * 1024 * 1024)
            throw StorageError("TAS needs 260 MB free on the temp drive");

        static std::atomic<unsigned long> serial{};
        HANDLE file = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 16; ++attempt) {
            const auto path = dir / (L"TAS-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(++serial) + L".bin");
            file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) break;
        }
        if (file == INVALID_HANDLE_VALUE) throw StorageError("Cannot create TAS temp file");
        mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, fileBytes, nullptr);
        CloseHandle(file);
        if (!mapping) throw StorageError("Cannot allocate TAS disk space");
    }
    ~Chunk() { CloseHandle(mapping); }
};

// A mapped drive can fail after MapViewOfFile succeeds. Keep SEH isolated
// from C++ object lifetimes and handle only mapped paging errors.
bool copyFrame(void* dst, const void* src) {
    __try {
        std::memcpy(dst, src, sizeof(TasFrame));
        return true;
    } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ?
        EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

struct Window {
    std::weak_ptr<Chunk> owner;
    std::byte* view{};
    std::size_t index{};
    ~Window() { reset(); }
    void reset() {
        if (view) UnmapViewOfFile(view);
        view = nullptr;
        owner.reset();
    }
    std::byte* get(const std::shared_ptr<Chunk>& chunk, std::size_t slot) {
        if (!view || index != slot || owner.lock() != chunk) {
            reset();
            view = static_cast<std::byte*>(MapViewOfFile(chunk->mapping, FILE_MAP_WRITE,
                0, static_cast<DWORD>(slot * blockBytes), blockBytes));
            if (!view) throw StorageError("Cannot map TAS temp file");
            owner = chunk;
            index = slot;
        }
        return view;
    }
};
}

struct FrameBlock {
    std::array<FrameActivity, framesPerBlock> signals{};
    FrameActivity summary;
    std::size_t written{};
    std::shared_ptr<Chunk> chunk;
    std::size_t slot{};
    std::weak_ptr<FramePool> pool;
    ~FrameBlock();
};

struct FramePool : std::enable_shared_from_this<FramePool> {
    Window reader, writer;
    std::vector<std::weak_ptr<Chunk>> chunks;

    std::shared_ptr<FrameBlock> allocate() {
        auto block = std::make_shared<FrameBlock>();
        for (auto it = chunks.rbegin(); it != chunks.rend(); ++it) {
            auto chunk = it->lock();
            if (chunk && !chunk->used.all()) {
                block->chunk = std::move(chunk);
                break;
            }
        }
        if (!block->chunk) {
            std::erase_if(chunks, [](const auto& c) { return c.expired(); });
            block->chunk = std::make_shared<Chunk>();
            chunks.push_back(block->chunk);
        }
        block->pool = weak_from_this();
        auto& used = block->chunk->used;
        while (used.test(block->slot)) ++block->slot;
        used.set(block->slot);
        return block;
    }
};

FrameBlock::~FrameBlock() {
    if (!chunk) return;
    chunk->used.reset(slot);
    // Mapped views can otherwise keep a delete-on-close file alive.
    if (chunk->used.none()) {
        if (auto owner = pool.lock()) {
            if (owner->reader.owner.lock() == chunk) owner->reader.reset();
            if (owner->writer.owner.lock() == chunk) owner->writer.reset();
        }
    }
}

DiskFrames DiskFrames::newTake() {
    if (!pool_) pool_ = std::make_shared<FramePool>();
    DiskFrames take;
    take.pool_ = pool_;
    return take;
}

void DiskFrames::push_back(const TasFrame& frame) {
    if (!pool_) pool_ = std::make_shared<FramePool>();
    const auto length = size();
    const auto previous = ranges_.size() < 2 ? 0 : ranges_[ranges_.size()-2].end;
    auto offset = empty() ? 0 : ranges_.back().offset + length - previous;
    const bool fresh = empty() || offset == framesPerBlock || ranges_.back().block.use_count() != 1 ||
                       offset != ranges_.back().block->written;
    if (fresh) offset = 0;
    auto block = fresh ? pool_->allocate() : ranges_.back().block;
    auto* dst = pool_->writer.get(block->chunk, block->slot) + offset * sizeof(frame);
    if (!copyFrame(dst, &frame)) throw StorageError("TAS disk write failed");
    block->signals[offset] = classify(frame);
    block->summary.include(block->signals[offset]);
    ++block->written;
    if (fresh) ranges_.push_back({std::move(block), 0, length + 1});
    else ++ranges_.back().end;
}

TasFrame DiskFrames::operator[](std::size_t index) const {
    const auto it = std::upper_bound(ranges_.begin(), ranges_.end(), index,
        [](auto i, const Range& r) { return i < r.end; });
    if (it == ranges_.end()) throw std::out_of_range("TAS frame index");
    const auto offset = it->offset + index - (it == ranges_.begin() ? 0 : (it-1)->end);
    auto* src = pool_->reader.get(it->block->chunk, it->block->slot) + offset * sizeof(TasFrame);
    TasFrame frame;
    if (!copyFrame(&frame, src)) throw StorageError("TAS disk read failed");
    return frame;
}

FrameActivity DiskFrames::activity(std::size_t first, std::size_t end) const {
    FrameActivity result;
    end = std::min(end, size());
    if (first >= end) return result;
    auto it = std::upper_bound(ranges_.begin(), ranges_.end(), first,
        [](auto i, const Range& r) { return i < r.end; });
    while (first < end) {
        const auto base = it == ranges_.begin() ? 0 : (it - 1)->end;
        const auto offset = it->offset + first - base;
        const auto next = std::min(it->end, end);
        // Only full blocks can use the summary. Punch-ins can split a block.
        if (next - first == framesPerBlock) result.include(it->block->summary);
        else for (auto i = first; i < next; ++i) result.include(it->block->signals[offset + (i - first)]);
        first = next;
        ++it;
    }
    return result;
}

void DiskFrames::appendRange(const DiskFrames& source, std::size_t start, std::size_t end) {
    if (start >= end) return;
    auto it = std::upper_bound(source.ranges_.begin(), source.ranges_.end(), start,
        [](auto i, const Range& r) { return i < r.end; });
    while (start < end) {
        const auto base = it == source.ranges_.begin() ? 0 : (it-1)->end;
        const auto next = std::min(end, it->end);
        const auto offset = it->offset + start - base;
        const auto previous = ranges_.size() < 2 ? 0 : ranges_[ranges_.size()-2].end;
        // Reunite adjacent slices when undo restores a split block.
        if (!empty() && ranges_.back().block == it->block &&
            ranges_.back().offset + size() - previous == offset) {
            ranges_.back().end += next - start;
        } else {
            ranges_.push_back({it->block, offset, size() + next - start});
        }
        start = next;
        ++it;
    }
}

void DiskFrames::exchange(std::size_t start, std::size_t count, DiskFrames& other) {
    if (start == 0 && count == size()) {
        ranges_.swap(other.ranges_);
        return;
    }
    auto updated = newTake();
    auto removed = newTake();
    updated.appendRange(*this, 0, start);
    updated.appendRange(other, 0, other.size());
    updated.appendRange(*this, start + count, size());
    removed.appendRange(*this, start, start + count);
    *this = std::move(updated);
    other = std::move(removed);
}

std::size_t DiskFrames::storageBytes() const {
    return ranges_.size() * blockBytes;
}

std::size_t DiskFrames::reservedBytes() const {
    if (!pool_) return 0;
    return fileBytes * std::count_if(pool_->chunks.begin(), pool_->chunks.end(),
        [](const auto& chunk) { return !chunk.expired(); });
}
