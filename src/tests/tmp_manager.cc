#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <vector>

#include "system/tmp_manager.h"

// The values that a query makes: ThreadTempInfo keeps those of one worker

typedef bool TestFunction();

// The pieces of memory in use, and how many were given back, by every new and delete of this program
static uint64_t pieces_in_use = 0;
static uint64_t pieces_freed = 0;

void* operator new(size_t size)
{
    void* memory = std::malloc(size == 0 ? 1 : size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    pieces_in_use++;
    return memory;
}

void operator delete(void* memory) noexcept
{
    if (memory != nullptr) {
        pieces_in_use--;
        pieces_freed++;
        std::free(memory);
    }
}

void operator delete(void* memory, size_t) noexcept
{
    operator delete(memory);
}

bool fails(bool ok, const std::string& what)
{
    if (!ok) {
        std::cerr << "FAILED: " << what << "\n";
    }
    return !ok;
}

// The i-th of many values that differ, of 0 to 300 bytes
std::string value(uint64_t i)
{
    return i == 0 ? "" : std::string(i % 293, 'x') + std::to_string(i);
}

constexpr uint64_t MANY = 100'000;

// Values that differ have ids of their own, counted from 0, and each keeps its id
bool ids()
{
    ThreadTempInfo values;
    const std::vector<std::string> different = { "", "a", "aa", "b", std::string("a\0b", 3) };

    bool error = false;
    for (int round = 0; round < 2; round++) {
        for (uint64_t i = 0; i < different.size(); i++) {
            error |= fails(values.get_id(different[i]) == i, "the id of value " + std::to_string(i));
        }
    }
    error |= fails(values.size() == different.size(), "each value is kept once");
    error |= fails(values.get(4) == different[4], "a value keeps its null bytes");
    error |= fails(values.get(0).data() != nullptr, "an empty value has a place too");
    return error;
}

// Values are found again after the table has grown, and a view of one holds while others come
bool many_values()
{
    ThreadTempInfo values;
    std::vector<std::string_view> views;
    for (uint64_t i = 0; i < MANY; i++) {
        values.get_id(value(i));
        views.push_back(values.get(i));
    }
    bool same_id = true;
    bool same_value = true;
    bool same_place = true;
    for (uint64_t i = 0; i < MANY; i++) {
        same_id &= values.get_id(value(i)) == i;
        same_value &= values.get(i) == value(i);
        same_place &= values.get(i).data() == views[i].data();
    }
    bool error = fails(same_id, "a value is found again among many");
    error |= fails(same_value, "an id gives its value among many");
    error |= fails(same_place, "a value stays where it is");
    return error;
}

// A value that needs more than a block
bool large_value()
{
    ThreadTempInfo values;
    const std::string large(3'000'000, 'x');
    values.get_id("before");
    values.get_id(large);
    values.get_id("after");
    bool error = fails(
        values.get(0) == "before" && values.get(2) == "after",
        "the values around a large one"
    );
    error |= fails(values.get(1) == large, "a large value");
    return error;
}

// After a reset nothing is left: neither the values nor their memory, which goes in a few pieces
bool reset()
{
    ThreadTempInfo values;
    const uint64_t in_use_before = pieces_in_use;
    for (uint64_t i = 0; i < MANY; i++) {
        values.get_id(value(i));
    }
    const uint64_t freed_before = pieces_freed;
    values.reset();
    // read before the messages, which take memory too
    const uint64_t in_use = pieces_in_use;
    const uint64_t freed = pieces_freed - freed_before;
    bool error = fails(in_use == in_use_before, "a reset gives all the memory back");
    error |= fails(freed < 100, "a reset does not go over the values");
    error |= fails(values.size() == 0 && values.get_id("b") == 0, "the ids start again");
    error |= fails(values.get_id("a") == 1 && values.get(0) == "b", "values are kept after a reset");
    return error;
}

int main()
{
    std::vector<TestFunction*> tests;

    tests.push_back(&ids);
    tests.push_back(&many_values);
    tests.push_back(&large_value);
    tests.push_back(&reset);

    auto error = false;

    for (auto& test_func : tests) {
        if (test_func()) {
            error = true;
        }
    }

    return error;
}
