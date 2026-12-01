#pragma once

// t7patch.conf: the flat key=value file the patch re-reads whenever its
// timestamp changes. The parsing here mirrors patch_config in
// src/Protection.cpp exactly, so the window shows what the DLL will do.

#include <cstdint>
#include <string>
#include <vector>

namespace cfg
{
	// Keys the DLL understands, in the order it writes them.
	inline constexpr const wchar_t* kConfigName = L"t7patch.conf";

	struct Entry
	{
		std::string key;   // empty for a line we do not recognise
		std::string value;
		std::string raw;   // the line as read, kept for round-tripping
	};

	class Config
	{
	public:
		// Reads the file; a missing file is not an error (saving creates it).
		bool load(const std::wstring& path);
		bool save() const;

		const std::wstring& path() const { return path_; }
		bool exists() const { return exists_; }
		std::uint64_t modified() const;

		std::string get(const std::string& key, const std::string& fallback = {}) const;
		// Matches the DLL's parse_flag: leading digits only, and only "1" is on.
		bool flag(const std::string& key, bool fallback) const;
		// Matches the DLL's parse_vkey: decimal or 0x hex, 1..0xFF, else 0.
		int vkey(const std::string& key, int fallback) const;

		void set(const std::string& key, const std::string& value);
		void setFlag(const std::string& key, bool on);
		void setVkey(const std::string& key, int virtualKey);

	private:
		int indexOf(const std::string& key) const;

		std::wstring path_;
		std::vector<Entry> entries_;
		bool exists_ = false;
	};

	// Resolves t7patch.conf: an explicit path (file or directory) first, then
	// next to this executable, then the Black Ops III install Steam reports,
	// then the usual install locations. The result may not exist yet.
	std::wstring findConfig(const std::wstring& explicitPath);

	// Last non-empty line of a text file, or empty. Used to read back what
	// the patch wrote into t7patch.unlocks.log.
	std::wstring lastLineOf(const std::wstring& path);

	// True while BlackOps3.exe is running, so the window can say whether a
	// change applies now or at the next launch. Never opens the process.
	bool gameIsRunning();
}
