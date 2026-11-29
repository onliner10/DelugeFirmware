#include "CppUTest/TestHarness.h"
#include "io/midi/host_sync.h"
#include <cstring>
#include <string>

using HostSync::buildSongInfoMessage;
using HostSync::Reason;

namespace {
/// Builds the message and returns its JSON part, after checking the SysEx framing around it.
std::string json(Reason reason, char const* dir, char const* name, size_t capacity = HostSync::kMaxMessageSize) {
	uint8_t buffer[2048];
	size_t len = buildSongInfoMessage(buffer, capacity, reason, dir, name);
	if (len == 0) {
		return "<none>";
	}
	CHECK(len <= capacity);
	uint8_t const header[] = {0xF0, 0x00, 0x21, 0x7B, 0x01, 0x06, 0x40};
	MEMCMP_EQUAL(header, buffer, sizeof(header));
	BYTES_EQUAL(0xF7, buffer[len - 1]);
	for (size_t i = 1; i < len - 1; i++) {
		CHECK(buffer[i] < 0x80); // SysEx data must be 7-bit
	}
	return std::string(reinterpret_cast<char*>(buffer) + sizeof(header), len - sizeof(header) - 1);
}
} // namespace

TEST_GROUP(HostSyncMessage){};

TEST(HostSyncMessage, savedSong) {
	STRCMP_EQUAL("{\"r\":\"load\",\"path\":\"SONGS/JAM14.XML\",\"name\":\"JAM14\",\"saved\":1}",
	             json(Reason::LOAD, "SONGS", "JAM14").c_str());
}

TEST(HostSyncMessage, reasons) {
	STRCMP_EQUAL("{\"r\":\"hello\",\"path\":\"SONGS/A.XML\",\"name\":\"A\",\"saved\":1}",
	             json(Reason::HELLO, "SONGS", "A").c_str());
	STRCMP_EQUAL("{\"r\":\"save\",\"path\":\"SONGS/LIVE/A.XML\",\"name\":\"A\",\"saved\":1}",
	             json(Reason::SAVE, "SONGS/LIVE", "A").c_str());
	STRCMP_EQUAL("<none>", json(Reason::NONE, "SONGS", "A").c_str());
}

TEST(HostSyncMessage, unsavedSongHasNoPath) {
	// A new Song has dirPath "SONGS" but no name
	STRCMP_EQUAL("{\"r\":\"new\",\"path\":\"\",\"name\":\"\",\"saved\":0}", json(Reason::NEW, "SONGS", "").c_str());
	STRCMP_EQUAL("{\"r\":\"new\",\"path\":\"\",\"name\":\"\",\"saved\":0}",
	             json(Reason::NEW, nullptr, nullptr).c_str());
}

TEST(HostSyncMessage, escaping) {
	STRCMP_EQUAL("{\"r\":\"load\",\"path\":\"SONGS/A\\\"B\\\\C.XML\",\"name\":\"A\\\"B\\\\C\",\"saved\":1}",
	             json(Reason::LOAD, "SONGS", "A\"B\\C").c_str());
	// Control bytes and bytes >= 0x80 (here UTF-8 for e-acute) are escaped one byte at a time; 0x7F is plain 7-bit
	STRCMP_EQUAL(
	    "{\"r\":\"load\",\"path\":\"SONGS/\\u0009\\u00c3\\u00a9\x7f.XML\",\"name\":\"\\u0009\\u00c3\\u00a9\x7f\","
	    "\"saved\":1}",
	    json(Reason::LOAD, "SONGS", "\t\xC3\xA9\x7F").c_str());
}

TEST(HostSyncMessage, longNameIsCutNotThePath) {
	// A path that can't fit at all: no message
	std::string huge(2000, 'N');
	STRCMP_EQUAL("<none>", json(Reason::LOAD, "SONGS", huge.c_str()).c_str());

	// A name that fits in the path but not twice: the name field is cut, the path stays whole
	std::string mid(400, 'M');
	std::string out = json(Reason::LOAD, "SONGS", mid.c_str());
	std::string fullPath = "\"path\":\"SONGS/" + mid + ".XML\"";
	CHECK(out.find(fullPath) != std::string::npos);
	CHECK(out.size() + 8 <= HostSync::kMaxMessageSize);
	CHECK(out.compare(out.size() - 12, 12, "\",\"saved\":1}") == 0);
}

TEST(HostSyncMessage, truncationNeverSplitsAnEscape) {
	// Each byte becomes a 6-char escape. Try every capacity from "path just fits" to "everything fits": the name must
	// always end on a whole escape, and the path must stay whole.
	std::string name(10, '\x01');
	std::string escaped;
	for (size_t i = 0; i < name.size(); i++) {
		escaped += "\\u0001";
	}
	int cutShort = 0;
	int complete = 0;
	for (size_t capacity = 64; capacity < 256; capacity++) {
		uint8_t buffer[256];
		size_t len = buildSongInfoMessage(buffer, capacity, Reason::NEW, "S", name.c_str());
		if (len == 0) {
			continue; // Path alone doesn't fit
		}
		CHECK(len <= capacity);
		std::string s(reinterpret_cast<char*>(buffer) + 7, len - 8);
		CHECK(s.find("\"path\":\"S/" + escaped + ".XML\"") != std::string::npos);
		size_t nameAt = s.find("\"name\":\"") + 8;
		size_t nameEnd = s.rfind("\",\"saved\":1}");
		CHECK(nameEnd + 12 == s.size());
		CHECK((nameEnd - nameAt) % 6 == 0);
		CHECK(s.compare(nameAt, nameEnd - nameAt, escaped, 0, nameEnd - nameAt) == 0);
		if (nameEnd - nameAt < escaped.size()) {
			cutShort++;
		}
		else {
			complete++;
		}
	}
	CHECK(cutShort > 0); // The loop did exercise truncation...
	CHECK(complete > 0); // ...and the uncut case
}
