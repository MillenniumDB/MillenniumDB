#pragma once

#include <cassert>
#include <cstdint>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

// The values that a query makes and the database does not store, such as strings, lists and paths:
// each once, under an id, until the worker starts its next query
class ThreadTempInfo {
public:
    // The id of a value, which is copied if it is new
    uint64_t get_id(std::string_view value);

    // The view holds until the reset, whatever is added
    std::string_view get(uint64_t id) const
    {
        return id_to_value[id];
    }

    // The number of values, whose ids are the numbers below it
    uint64_t size() const
    {
        return id_to_value.size();
    }

    // Forgets the values and gives all their memory back, by the block and not value by value: a
    // query that made millions of them costs the next ones nothing
    void reset()
    {
        *this = ThreadTempInfo();
    }

private:
    // A place of the hash table. The id is stored plus one: 0 is a free place
    struct Slot {
        uint64_t hash = 0;
        uint64_t id_plus_one = 0;
    };

    std::vector<std::string_view> id_to_value;

    // The bytes of the values, one value after another, in blocks that are never moved
    std::vector<std::unique_ptr<char[]>> blocks;
    char* free_bytes = nullptr;
    uint64_t num_free_bytes = 0;

    // A hash table whose size is a power of two, at most half full: a value is at the first place
    // that was free, from the one that its hash gives onwards
    std::vector<Slot> slots;

    void grow_slots();
    std::string_view copy(std::string_view value);
};

class TmpManager {
public:
    // necessary to be called before first usage
    static void init(int num_workers);

    ~TmpManager();

    std::string_view get_str(uint64_t id) const;

    void print_str(std::ostream& os, uint64_t id) const;

    uint64_t print_to_buffer(char* buffer, uint64_t id);

    uint64_t get_str_id(const std::string&);

    uint64_t get_bytes_id(const char* bytes, uint64_t size);

    // should be called at the start of every query
    void reset(uint_fast32_t worker_idx);

private:
    TmpManager(int num_workers);

    std::vector<ThreadTempInfo> info;
};

extern TmpManager& tmp_manager; // global object
