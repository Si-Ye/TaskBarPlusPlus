#include "HwinfoSharedMemory.h"
#include "test_harness.h"
#include <limits>
#include <thread>

using namespace tm_sensors;
namespace {
constexpr int64_t now = 1800000000000LL;
template <class T> void Put(std::vector<unsigned char>& bytes, size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}
void Text(std::vector<unsigned char>& bytes, size_t offset, const char* value) {
    std::memcpy(bytes.data() + offset, value, std::strlen(value) + 1);
}
std::vector<unsigned char> Fixture(uint32_t version = 2) {
    const uint32_t sensor_size = version == 1 ? 264 : 392;
    const uint32_t reading_size = version == 1 ? 316 : 460;
    const uint32_t sensor_offset = 64;
    const uint32_t reading_offset = sensor_offset + 3 * sensor_size;
    std::vector<unsigned char> bytes(reading_offset + 6 * reading_size);
    Put(bytes, 0, hwinfo::kActive); Put(bytes, 4, version); Put(bytes, 8, uint32_t(1));
    Put(bytes, 12, now / 1000); Put(bytes, 20, sensor_offset); Put(bytes, 24, sensor_size);
    Put(bytes, 28, uint32_t(3)); Put(bytes, 32, reading_offset); Put(bytes, 36, reading_size);
    Put(bytes, 40, uint32_t(6)); Put(bytes, 44, uint32_t(2000));
    for (uint32_t i = 0; i < 3; ++i) {
        const size_t group = sensor_offset + i * sensor_size;
        Put(bytes, group, i + 100); Put(bytes, group + 4, uint32_t(0));
        Text(bytes, group + 8, i == 0 ? "CPU [#0]" : i == 1 ? "GPU [#0]" : "GPU [#1]");
        for (uint32_t p = 0; p < 2; ++p) {
            const size_t reading = reading_offset + (i * 2 + p) * reading_size;
            Put(bytes, reading, p == 0 ? uint32_t(1) : uint32_t(5));
            Put(bytes, reading + 4, i); Put(bytes, reading + 8, p);
            Text(bytes, reading + 12, i == 0 ? (p == 0 ? "CPU Package" : "CPU Package Power") :
                (p == 0 ? "GPU Temperature" : "GPU Power"));
            Text(bytes, reading + 268, p == 0 ? "C" : "W");
            Put(bytes, reading + 284, p == 0 ? 40.0 + i * 10 : 25.0 + i * 50);
        }
    }
    return bytes;
}
size_t Reading(const std::vector<unsigned char>& bytes, uint32_t index) {
    return hwinfo::Scalar<uint32_t>(bytes.data(), 32) + index * hwinfo::Scalar<uint32_t>(bytes.data(), 36);
}
void PublishedReadings() {
    for (uint32_t version : {1, 2}) {
        auto bytes = Fixture(version);
        const auto cpu = hwinfo::Select(bytes, "cpu.temperature_c", now);
        TM_CHECK(cpu.valid); TM_CHECK_EQ(cpu.value, 40.0); TM_CHECK_EQ(cpu.timestamp_ms, now);
        const auto gpu = hwinfo::Select(bytes, "gpu.temperature_c", now);
        TM_CHECK(gpu.valid); TM_CHECK_EQ(gpu.value, 60.0);
        const auto power = hwinfo::Select(bytes, "gpu.power_w", now);
        TM_CHECK(power.valid); TM_CHECK_EQ(power.value, 200.0); TM_CHECK(power.unit == "W");
        Text(bytes, Reading(bytes, 1) + 268, "mW");
        Put(bytes, Reading(bytes, 1) + 284, 25000.0);
        TM_CHECK_EQ(hwinfo::Select(bytes, "cpu.power_w", now).value, 25.0);
        TM_CHECK(!hwinfo::Select(bytes, "disk.temperature_c", now).valid);
        Text(bytes, 64 + 8, "S.M.A.R.T.: Test NVMe");
        Text(bytes, Reading(bytes, 0) + 12, "Drive Temperature");
        auto disk = hwinfo::Select(bytes, "disk.temperature_c", now);
        TM_CHECK(disk.valid); TM_CHECK_EQ(disk.value, 40.0);
    }
}
void InvalidLayoutAndStale() {
    auto bytes = Fixture();
    for (size_t offset : {size_t(0), size_t(4), size_t(8), size_t(20), size_t(24), size_t(28), size_t(32), size_t(36), size_t(40)}) {
        auto bad = bytes; Put(bad, offset, uint32_t(0xffffffff));
        TM_CHECK(!hwinfo::Select(bad, "cpu.temperature_c", now).valid);
    }
    auto bad = bytes; bad.resize(100);
    TM_CHECK(!hwinfo::Select(bad, "cpu.temperature_c", now).valid);
    Put(bytes, 12, now / 1000 - 30);
    TM_CHECK(hwinfo::Select(bytes, "cpu.temperature_c", now).status == "stale");
    Put(bytes, 12, now / 1000 + 60);
    TM_CHECK(!hwinfo::Select(bytes, "cpu.temperature_c", now).valid);
}
void InvalidReadingAndAmbiguity() {
    auto bytes = Fixture();
    Put(bytes, Reading(bytes, 0) + 284, std::numeric_limits<double>::quiet_NaN());
    TM_CHECK(!hwinfo::Select(bytes, "cpu.temperature_c", now).valid);
    bytes = Fixture(); Text(bytes, Reading(bytes, 1) + 268, "V");
    TM_CHECK(!hwinfo::Select(bytes, "cpu.power_w", now).valid);
    bytes = Fixture(); Put(bytes, Reading(bytes, 0) + 4, uint32_t(999));
    TM_CHECK(!hwinfo::Select(bytes, "cpu.temperature_c", now).valid);
    bytes = Fixture();
    std::memset(bytes.data() + Reading(bytes, 0) + 12, 'X', 128);
    TM_CHECK(!hwinfo::Select(bytes, "cpu.temperature_c", now).valid);
    bytes = Fixture(); Text(bytes, Reading(bytes, 3) + 12, "GPU ASIC Power");
    Text(bytes, Reading(bytes, 5) + 12, "GPU ASIC Power");
    TM_CHECK(!hwinfo::Select(bytes, "gpu.power_w", now).valid);
}
void IsolatedReadOnlyMapping() {
    const std::wstring unique = L"Local\\TBPP_HWINFO_TEST_" + std::to_wstring(GetCurrentProcessId());
    const std::wstring mutex_name = unique + L"_MUTEX";
    auto bytes = Fixture();
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        static_cast<DWORD>(bytes.size()), unique.c_str());
    TM_CHECK(mapping != nullptr);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    TM_CHECK(mutex != nullptr);
    auto* view = static_cast<unsigned char*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, bytes.size()));
    TM_CHECK(view != nullptr);
    if (!view) { CloseHandle(mutex); CloseHandle(mapping); return; }
    std::memcpy(view, bytes.data(), bytes.size());
    std::vector<unsigned char> copy;
    std::string error;
    TM_CHECK(hwinfo::ReadExisting(copy, error, unique.c_str(), mutex_name.c_str()));
    TM_CHECK(copy == bytes);
    TM_CHECK(std::memcmp(view, bytes.data(), bytes.size()) == 0);
    HANDLE held = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread publisher([&] {
        WaitForSingleObject(mutex, INFINITE); SetEvent(held);
        WaitForSingleObject(release, INFINITE); ReleaseMutex(mutex);
    });
    WaitForSingleObject(held, INFINITE);
    TM_CHECK(!hwinfo::ReadExisting(copy, error, unique.c_str(), mutex_name.c_str()));
    SetEvent(release); publisher.join(); CloseHandle(held); CloseHandle(release);
    UnmapViewOfFile(view); CloseHandle(mutex); CloseHandle(mapping);
    TM_CHECK(!hwinfo::ReadExisting(copy, error, unique.c_str(), mutex_name.c_str()));
}
}
int main() {
    tm_test::RunAll({{"PublishedReadings", PublishedReadings},
        {"InvalidLayoutAndStale", InvalidLayoutAndStale},
        {"InvalidReadingAndAmbiguity", InvalidReadingAndAmbiguity},
        {"IsolatedReadOnlyMapping", IsolatedReadOnlyMapping}}, "hwinfo");
    return tm_test::FailureCount() == 0 ? 0 : 1;
}
