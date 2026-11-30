// HC27: the 2028 draft pick trades (see draft_picks.h).
//
// The career database is an EA TDB in guest memory, laid out as in a save (tools/roster_import/tdb.py):
// "DB" 00 08, the database size and table count, a directory of (reversed name, offset) pairs, then
// each table: a 36-byte header (record size at +4, capacity and count at +16/+18, field count at +24),
// 16-byte field definitions (type, bit offset, reversed name, bit count) and the bit-packed records,
// most significant bit first.

#include "common/draft_picks.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "common/edition.h"
#include "memory.h"

namespace hc09::edition
{
#ifdef HC09_EDITION_HC27
    namespace
    {
        struct Trade
        {
            int draft, round, from, to, original;  // original: 0 = from's own pick, or one it acquired
        };

        const std::vector<Trade>& Trades()
        {
            static const std::vector<Trade> trades = [] {
                std::vector<Trade> list;
                std::ifstream file("hc27\\draft_picks.txt");
                std::string line;
                while (std::getline(file, line))
                {
                    if (line.empty() || line[0] == '#')
                        continue;
                    std::istringstream fields(line);
                    Trade trade{};
                    if (fields >> trade.draft >> trade.round >> trade.from >> trade.to)
                    {
                        fields >> trade.original;
                        list.push_back(trade);
                    }
                }
                return list;
            }();
            return trades;
        }

        struct DeadMoney
        {
            uint32_t now = 0, next = 0;  // this season's penalty and the next's, $10,000s
            uint32_t charged = 0;        // all the team has charged against it this season (0: not known), $10,000s
        };

        // Team id -> its dead money (hc27\dead_money.txt: team id, this season's penalty and the next's, and
        // optionally all the team has charged against it this season, in dollars).
        const std::vector<std::pair<uint32_t, DeadMoney>>& DeadMoneys()
        {
            static const std::vector<std::pair<uint32_t, DeadMoney>> teams = [] {
                std::vector<std::pair<uint32_t, DeadMoney>> list;
                std::ifstream file("hc27\\dead_money.txt");
                std::string line;
                while (std::getline(file, line))
                {
                    if (line.empty() || line[0] == '#')
                        continue;
                    std::istringstream fields(line);
                    uint64_t team = 0, now = 0, next = 0, charged = 0;
                    if (!(fields >> team >> now >> next) || team < 1 || team > 32)
                        continue;
                    if (!(fields >> charged))
                        charged = 0;
                    list.push_back({ uint32_t(team), { uint32_t((now + 5000) / 10000), uint32_t((next + 5000) / 10000),
                                                       uint32_t((charged + 5000) / 10000) } });
                }
                return list;
            }();
            return teams;
        }

        uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

        struct Field
        {
            uint32_t offset = 0, bits = 0;
        };

        // A table in guest memory.
        struct Table
        {
            uint8_t* records = nullptr;
            uint32_t recordBytes = 0, count = 0;

            bool Read(uint8_t* table)
            {
                recordBytes = Be32(table + 4);
                count = uint32_t(table[18]) << 8 | table[19];
                const uint32_t fields = table[24];
                if (recordBytes == 0 || recordBytes > 1024 || fields > 128)
                    return false;
                defs = table + 36;
                fieldCount = fields;
                records = table + 36 + fields * 16;
                return true;
            }

            // A table the game is using: it keeps its tables apart from the database it loaded (whose
            // directory then no longer leads to them) and puts them back together only to save. The table
            // object, from its name (as in the directory, "MAET"): its records' address 8 bytes before, the
            // record size at +4, the record's bits at +8, the capacity at +40 and the count at +44 (16-bit),
            // the field definitions from +56.
            bool ReadLive(uint8_t* name)
            {
                recordBytes = Be32(name + 4);
                const uint32_t bits = Be32(name + 8), at = Be32(name - 8);
                const uint32_t capacity = uint32_t(name[40]) << 8 | name[41];
                count = uint32_t(name[44]) << 8 | name[45];
                if (recordBytes == 0 || recordBytes > 1024 || bits > recordBytes * 8 || bits + 8 <= recordBytes * 8 || count > capacity ||
                    at < 0x40000000 || uint64_t(at) + uint64_t(capacity) * recordBytes > 0xC0000000)
                    return false;
                defs = name + 56;
                fieldCount = 0;
                while (fieldCount < 128)
                {
                    const uint8_t* def = defs + fieldCount * 16;
                    if (Be32(def) > 4 || Be32(def + 12) == 0 || Be32(def + 4) + Be32(def + 12) > bits)
                        break;
                    fieldCount++;
                }
                records = GuestToHost(at);
                return fieldCount > 0;
            }

            // A field by its name as stored (reversed: "DIPD" is DPID).
            bool Find(const char* name, Field& field) const
            {
                for (uint32_t f = 0; f < fieldCount; f++)
                {
                    const uint8_t* def = defs + f * 16;
                    if (std::memcmp(def + 8, name, 4) == 0)
                    {
                        field = { Be32(def + 4), Be32(def + 12) };
                        return field.bits > 0 && field.bits <= 32 && field.offset + field.bits <= recordBytes * 8;
                    }
                }
                return false;
            }

            uint32_t Get(uint32_t record, const Field& field) const
            {
                const uint8_t* base = records + size_t(record) * recordBytes;
                uint32_t value = 0;
                for (uint32_t i = 0; i < field.bits; i++)
                {
                    const uint32_t bit = field.offset + i;
                    value = value << 1 | ((base[bit / 8] >> (7 - bit % 8)) & 1);
                }
                return value;
            }

            void Set(uint32_t record, const Field& field, uint32_t value) const
            {
                uint8_t* base = records + size_t(record) * recordBytes;
                for (uint32_t i = 0; i < field.bits; i++)
                {
                    const uint32_t bit = field.offset + i;
                    const uint8_t mask = uint8_t(1 << (7 - bit % 8));
                    if ((value >> (field.bits - 1 - i)) & 1)
                        base[bit / 8] |= mask;
                    else
                        base[bit / 8] &= uint8_t(~mask);
                }
            }

        private:
            const uint8_t* defs = nullptr;
            uint32_t fieldCount = 0;
        };

        // A DRPK table.
        struct Picks : Table
        {
            Field owner, original, number, year;  // DPID, DPOD, DPNM, DPYO
        };

        bool ReadPicks(uint8_t* table, Picks& picks)
        {
            return picks.Read(table) && picks.count == 448 && picks.recordBytes <= 64 && picks.Find("DIPD", picks.owner) &&
                   picks.Find("DOPD", picks.original) && picks.Find("MNPD", picks.number) && picks.Find("OYPD", picks.year);
        }

        // The dead money for a career's TEAM table (one with the 32 teams and their salary cap penalties),
        // while no team has a penalty for this season. This season's penalty is what the team has charged
        // against it beyond its team salary as the career starts (the 53 largest cap numbers of the players
        // the career gave it), so that its cap room is the real one; the file's own figure without the
        // team salary. Returns whether it changed the table.
        bool ApplyDeadMoney(const Table& teams)
        {
            Field id, now, next, salary;  // TGID, TCP0 (this season's penalty), TCP1 (the next's), TMSA
            if (DeadMoneys().empty() || teams.count < 32 || teams.count > 64 || !teams.Find("DIGT", id) || !teams.Find("0PCT", now) ||
                !teams.Find("1PCT", next))
                return false;
            const bool salaries = teams.Find("ASMT", salary);
            int32_t rows[33];
            std::fill(std::begin(rows), std::end(rows), -1);
            for (uint32_t r = 0; r < teams.count; r++)
            {
                const uint32_t team = teams.Get(r, id);
                if (team >= 1 && team <= 32)
                {
                    if (teams.Get(r, now) != 0)
                        return false;  // given before, or a team has released a player this season since
                    rows[team] = int32_t(r);
                }
            }
            if (std::count(std::begin(rows) + 1, std::end(rows), -1) != 0)
                return false;
            const auto clamp = [](uint64_t value, const Field& field) { return uint32_t(std::min<uint64_t>(value, (1ull << field.bits) - 1)); };
            uint64_t total = 0;
            for (const auto& [team, money] : DeadMoneys())
            {
                const uint32_t r = uint32_t(rows[team]);
                const uint32_t teamSalary = salaries ? teams.Get(r, salary) : 0;
                const uint32_t penalty = money.charged && teamSalary ? (money.charged > teamSalary ? money.charged - teamSalary : 0) : money.now;
                teams.Set(r, now, clamp(penalty, now));
                // The next season's may have one already: a player released as the career was made.
                teams.Set(r, next, clamp(uint64_t(teams.Get(r, next)) + money.next, next));
                total += penalty;
            }
            std::fprintf(stderr, "[hc27] career dead money: %zu teams, $%.1fM this season\n", DeadMoneys().size(), total / 100.0);
            return true;
        }

        // The 2028 trades for one pick table, when its next draft is 2027 (Chicago's first-round pick
        // held by Tennessee, from the template) and its 2028 picks are untouched.
        // Returns whether it changed the table.
        bool Apply(const Picks& picks)
        {
            constexpr uint32_t kChicago = 1, kTennessee = 30;
            const auto round = [&](uint32_t r) { return picks.Get(r, picks.number) / 32 + 1; };
            bool nextIs2027 = false;
            for (uint32_t r = 0; r < picks.count; r++)
                if (picks.Get(r, picks.year) == 0 && round(r) == 1 && picks.Get(r, picks.original) == kChicago &&
                    picks.Get(r, picks.owner) == kTennessee)
                    nextIs2027 = true;
            if (!nextIs2027)
                return false;
            for (uint32_t r = 0; r < picks.count; r++)
                if (picks.Get(r, picks.year) == 1 && picks.Get(r, picks.owner) != picks.Get(r, picks.original))
                    return false;  // applied before, or traded in the career since

            int moved = 0;
            for (const Trade& trade : Trades())
            {
                if (trade.draft != 2028)
                    continue;
                const uint32_t own = trade.original ? uint32_t(trade.original) : uint32_t(trade.from);
                int chosen = -1;
                for (uint32_t r = 0; r < picks.count && chosen < 0; r++)
                    if (picks.Get(r, picks.year) == 1 && round(r) == uint32_t(trade.round) && picks.Get(r, picks.original) == own &&
                        picks.Get(r, picks.owner) == uint32_t(trade.from))
                        chosen = int(r);
                for (uint32_t r = 0; r < picks.count && chosen < 0; r++)  // a pick `from` acquired
                    if (picks.Get(r, picks.year) == 1 && round(r) == uint32_t(trade.round) && picks.Get(r, picks.owner) == uint32_t(trade.from))
                        chosen = int(r);
                if (chosen < 0)
                    continue;
                picks.Set(uint32_t(chosen), picks.owner, uint32_t(trade.to));
                moved++;
            }
            std::fprintf(stderr, "[hc27] career draft picks: %d trades of 2028 picks applied\n", moved);
            return moved > 0;
        }

        const std::vector<uint32_t>& CrcTable()
        {
            static const std::vector<uint32_t> values = [] {
                std::vector<uint32_t> table(256);
                for (uint32_t i = 0; i < 256; i++)
                {
                    uint32_t c = i << 24;
                    for (int k = 0; k < 8; k++)
                        c = (c & 0x80000000) ? (c << 1) ^ 0x04C11DB7 : c << 1;
                    table[i] = c;
                }
                return table;
            }();
            return values;
        }

        void PutBe32(uint8_t* p, uint32_t value)
        {
            p[0] = uint8_t(value >> 24), p[1] = uint8_t(value >> 16), p[2] = uint8_t(value >> 8), p[3] = uint8_t(value);
        }

        // The CRC that ends each table, over everything after its header (tdb.py table_crc): MSB-first
        // CRC-32, initial value 0xFFFFFFFF, no final xor. The game writes it to a save as it is in memory.
        void FixTableCrc(uint8_t* table, uint8_t* end)
        {
            uint32_t crc = 0xFFFFFFFF;
            for (const uint8_t* p = table + 36; p < end - 4; p++)
                crc = CrcTable()[(crc >> 24) ^ *p] ^ (crc << 8);
            PutBe32(end - 4, crc);
        }

        // The save container's checksum (tdb.py ea_crc, the game's sub_82F0D220).
        uint32_t ContainerCrc(const uint8_t* data, size_t size)
        {
            if (size < 4)
                return 0;
            uint32_t crc = ~Be32(data);
            for (size_t i = 4; i < size; i++)
                crc = CrcTable()[crc >> 24] ^ ((crc << 8) | data[i]);
            return ~crc;
        }

        // Applies the 2028 trades to the database at `db` (at most `limit` bytes) if it holds a career's
        // picks that want them. Returns whether it changed anything.
        bool ApplyToDatabase(uint8_t* db, uint64_t limit)
        {
            if (limit < 64 || db[0] != 'D' || db[1] != 'B' || db[2] != 0 || db[3] != 8)
                return false;
            const uint32_t size = Be32(db + 8), tables = Be32(db + 16);
            if (tables == 0 || tables > 256 || size < 64 || size > limit)
                return false;
            const uint8_t* directory = db + 24;
            uint8_t* data = db + 24 + tables * 8 + 4;
            bool changed = false;
            for (uint32_t t = 0; t < tables; t++)
            {
                uint8_t* table = data + Be32(directory + t * 8 + 4);
                if (table < data || table + 36 > db + size)
                    continue;
                if (std::memcmp(directory + t * 8, "KPRD", 4) == 0)
                {
                    Picks picks;
                    if (!ReadPicks(table, picks) || picks.records + size_t(picks.count) * picks.recordBytes > db + size || !Apply(picks))
                        continue;
                }
                else
                {
                    Table teams;
                    if (std::memcmp(directory + t * 8, "MAET", 4) != 0 || !teams.Read(table) ||
                        teams.records + size_t(teams.count) * teams.recordBytes > db + size || !ApplyDeadMoney(teams))
                        continue;
                }
                // The table runs up to the next one in the database (or the database's end).
                uint8_t* end = db + size;
                for (uint32_t other = 0; other < tables; other++)
                {
                    uint8_t* start = data + Be32(directory + other * 8 + 4);
                    if (start > table && start < end)
                        end = start;
                }
                FixTableCrc(table, end);
                changed = true;
            }
            return changed;
        }
    }

    void ApplyDraftPickTrades()
    {
        if (Trades().empty() && DeadMoneys().empty())
            return;
        // The databases are allocated from the game's heaps: pool and virtual (0x40000000-0x70000000) or
        // physical (0xA0000000-0xC0000000).
        const std::pair<uint32_t, uint32_t> heaps[] = { { 0x40000000, 0x70000000 }, { 0xA0000000, 0xC0000000 } };
        // The live TEAM table (see Table::ReadLive) gets the dead money now, so the rest of the session has it.
        if (!DeadMoneys().empty())
            for (auto [low, high] : heaps)
                for (uint32_t address = low + 8; address < high - 64; address += 4)
                {
                    uint8_t* name = GuestToHost(address);
                    Table teams;
                    if (std::memcmp(name, "MAET", 4) == 0 && teams.ReadLive(name) && ApplyDeadMoney(teams))
                        break;
                }
        for (auto [low, high] : heaps)
            for (uint32_t address = low; address < high - 64; address += 4)
            {
                uint8_t* db = GuestToHost(address);
                if (db[0] == 'D' && db[1] == 'B' && db[2] == 0 && db[3] == 8)
                    ApplyToDatabase(db, high - address);
            }
    }

    void ApplyDraftPickTradesToSave(const std::filesystem::path& file)
    {
        if (Trades().empty() && DeadMoneys().empty())
            return;
        std::vector<uint8_t> save;
        {
            std::ifstream in(file, std::ios::binary);
            save.assign(std::istreambuf_iterator<char>(in), {});
        }
        // MC02 container: "MC02", file size, section 1 and 2 sizes, their checksums, the checksum of the
        // 24 bytes before it; then section 1 and section 2 (the database).
        if (save.size() < 28 || std::memcmp(save.data(), "MC02", 4) != 0)
            return;
        const size_t size1 = Be32(save.data() + 8), size2 = Be32(save.data() + 12);
        if (28 + size1 + size2 > save.size())
            return;
        // Section 2 holds the career database after other data: try each database header in it.
        bool changed = false;
        const size_t start = 28 + size1, end = start + size2;
        for (size_t at = start; at + 64 < end; at++)
            if (save[at] == 'D' && save[at + 1] == 'B' && save[at + 2] == 0 && save[at + 3] == 8)
                changed |= ApplyToDatabase(save.data() + at, end - at);
        if (!changed)
            return;
        PutBe32(save.data() + 16, ContainerCrc(save.data() + 28, size1));
        PutBe32(save.data() + 20, ContainerCrc(save.data() + 28 + size1, size2));
        PutBe32(save.data() + 24, ContainerCrc(save.data(), 24));
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(save.data()), std::streamsize(save.size()));
        std::fprintf(stderr, "[hc27] career draft picks: %s updated\n", file.filename().string().c_str());
    }
#else
    void ApplyDraftPickTrades() {}
    void ApplyDraftPickTradesToSave(const std::filesystem::path&) {}
#endif
}
