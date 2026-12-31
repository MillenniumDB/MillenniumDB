#include "tmp_manager.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <functional>

#include "query/query_context.h"

// memory for the object
static typename std::aligned_storage<sizeof(TmpManager), alignof(TmpManager)>::type temporal_manager_buf;
// global object
TmpManager& tmp_manager = reinterpret_cast<TmpManager&>(temporal_manager_buf);

uint64_t ThreadTempInfo::get_id(std::string_view value)
{
    if (2 * id_to_value.size() >= slots.size()) {
        grow_slots();
    }
    const uint64_t hash = std::hash<std::string_view>()(value);
    const uint64_t mask = slots.size() - 1;
    uint64_t place = hash & mask;
    while (slots[place].id_plus_one != 0) {
        const uint64_t id = slots[place].id_plus_one - 1;
        if (slots[place].hash == hash && id_to_value[id] == value) {
            return id;
        }
        place = (place + 1) & mask;
    }
    id_to_value.push_back(copy(value));
    slots[place] = { hash, id_to_value.size() };
    return id_to_value.size() - 1;
}

std::string_view ThreadTempInfo::copy(std::string_view value)
{
    if (blocks.empty() || value.size() > num_free_bytes) {
        // each block is twice as large as the one before, from 4 KB to 1 MB, or larger still for a
        // value that needs it
        const uint64_t usual_size = uint64_t { 4096 } << std::min<size_t>(blocks.size(), 8);
        const uint64_t size = std::max<uint64_t>(usual_size, value.size());
        blocks.push_back(std::unique_ptr<char[]>(new char[size]));
        free_bytes = blocks.back().get();
        num_free_bytes = size;
    }
    char* bytes = free_bytes;
    std::copy(value.begin(), value.end(), bytes);
    free_bytes += value.size();
    num_free_bytes -= value.size();
    return std::string_view(bytes, value.size());
}

void ThreadTempInfo::grow_slots()
{
    std::vector<Slot> larger(std::max<size_t>(64, 2 * slots.size()));
    const uint64_t mask = larger.size() - 1;
    for (const auto& slot : slots) {
        if (slot.id_plus_one != 0) {
            uint64_t place = slot.hash & mask;
            while (larger[place].id_plus_one != 0) {
                place = (place + 1) & mask;
            }
            larger[place] = slot;
        }
    }
    slots = std::move(larger);
}

void TmpManager::init(int num_workers)
{
    new (&tmp_manager) TmpManager(num_workers); // placement new
}

TmpManager::TmpManager(int num_workers)
{
    for (int i = 0; i < num_workers; i++) {
        info.emplace_back();
    }
}

TmpManager::~TmpManager() { }

void TmpManager::reset(uint_fast32_t worker_idx)
{
    info[worker_idx].reset();
}

std::string_view TmpManager::get_str(uint64_t id) const
{
    auto idx = get_query_ctx().thread_info.worker_index;
    auto& _info = info[idx];
    assert(id < _info.size() && "Invalid string id"); // handle error?
    return _info.get(id);
}

void TmpManager::print_str(std::ostream& os, uint64_t id) const
{
    auto idx = get_query_ctx().thread_info.worker_index;
    auto& _info = info[idx];
    if (id >= _info.size())
        return; // handle error?
    os << _info.get(id);
}

uint64_t TmpManager::print_to_buffer(char* buffer, uint64_t id)
{
    auto idx = get_query_ctx().thread_info.worker_index;
    auto& _info = info[idx];
    if (id >= _info.size())
        return 0;
    const auto value = _info.get(id);
    memcpy(buffer, value.data(), value.size());
    return value.size();
}

uint64_t TmpManager::get_str_id(const std::string& str)
{
    return get_bytes_id(str.data(), str.size());
}

uint64_t TmpManager::get_bytes_id(const char* bytes, uint64_t size)
{
    auto idx = get_query_ctx().thread_info.worker_index;
    return info[idx].get_id(std::string_view(bytes, size));
}
