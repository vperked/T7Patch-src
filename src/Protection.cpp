#include "Protection.h"
#include "ReportLog.h"
#include "StatsUnlock.h"
#include "LootSpin.h"
#include "StatsEditor.h"
#include "StatsDdl.h"

#include <atomic>
#include <mutex>
#include <random>

bool Protection::IsFriendsOnly = false;
bool Protection::IsAutoInstallModsEnabled = false;
__int64 Protection::PrivatePassword[3] = {};
char Protection::CustomName[16] = { 0 };
Protection::PacketInspector Protection::handle_packet_callbacks[256] = {};
__int64 Protection::Old_lobbymsgprints = 0;
__int64 Protection::CachedRetnAddy = 0;
// Must be resolved eagerly: Protection::ExceptHook resumes threads through this
// pointer, and a NULL here turns every handled fault into a fatal AV at 0.
tZwContinue Protection::ZwContinue = reinterpret_cast<tZwContinue>(
	GetProcAddress(GetModuleHandleA("ntdll.dll"), "ZwContinue"));
tI_stricmp Protection::I_stricmp = nullptr;
// Substituted for NULL localisation strings in the Lua crash fixes below.
static char EmptyLocalizedText[4] = {};
char* Protection::UILocalizeDefaultText = EmptyLocalizedText;
tLobbyMsgRW_PackageInt Protection::LobbyMsgRW_PackageInt = nullptr;
tLobbyMsgRW_PackageUChar Protection::LobbyMsgRW_PackageUChar = nullptr;
tLobbyMsgRW_PackageString Protection::LobbyMsgRW_PackageString = nullptr;
tLobbyMsgRW_PackageXuid Protection::LobbyMsgRW_PackageXuid = nullptr;
tLobbyMsgRW_PackageBool Protection::LobbyMsgRW_PackageBool = nullptr;
tLobbyMsgRW_PackageUInt Protection::LobbyMsgRW_PackageUInt = nullptr;
tLobbyMsgRW_PackageShort Protection::LobbyMsgRW_PackageShort = nullptr;
tLobbyMsgRW_PackageUInt64 Protection::LobbyMsgRW_PackageUInt64 = nullptr;
tLobbyMsgRW_PackageArrayStart Protection::LobbyMsgRW_PackageArrayStart = nullptr;
tLobbyMsgRW_PackageElement Protection::LobbyMsgRW_PackageElement = nullptr;
tLobbyMsgRW_PackageGlob Protection::LobbyMsgRW_PackageGlob = nullptr;
tMsgMutableClientInfo_Package Protection::MsgMutableClientInfo_Package = nullptr;
tdwInstantHandleLobbyMessage Protection::dwInstantHandleLobbyMessage = nullptr;
tLobbyMsgRW_PackageFloat Protection::LobbyMsgRW_PackageFloat = nullptr;
tMSG_ReadData Protection::MSG_ReadData = nullptr;
tLobbyMsgRW_PrepReadData Protection::LobbyMsgRW_PrepReadData = nullptr;
tLobbySession_GetControllingLobbySession Protection::LobbySession_GetControllingLobbySession = nullptr;
tLobbySession_GetSession Protection::LobbySession_GetSession = nullptr;
tLobbySession_GetClientByClientNum Protection::LobbySession_GetClientByClientNum = nullptr;
tCbuf_AddText Protection::Cbuf_AddText = nullptr;

EXPORT void SetFriendsOnly(bool isFriendsOnly)
{
	Protection::IsFriendsOnly = isFriendsOnly;
}

EXPORT void SetAutoInstallMods(bool isEnabled)
{
	Protection::IsAutoInstallModsEnabled = isEnabled;
}

EXPORT void SetPlayerName(const char* name)
{
	if (!name || !*name || strlen(name) >= sizeof(Protection::CustomName))
	{
		return;
	}
	memset(Protection::CustomName, 0, sizeof(Protection::CustomName));
	t7::copy_string(Protection::CustomName, name);

	t7::copy_string(reinterpret_cast<char*>(pUserData + 0x8), sizeof(Protection::CustomName), Protection::CustomName);
	t7::copy_string(reinterpret_cast<char*>(pNameBuffer), sizeof(Protection::CustomName), Protection::CustomName);
}

EXPORT void SetNetworkPassword(const char* pass)
{
	if (!pass || !*pass)
	{
		Protection::SetNetworkPassword(0);
	}
	else
	{
		Protection::SetNetworkPassword(GSCUHashing::canon_hash64(pass));
	}
}

IHOOK_HEADER(IsProcessorFeaturePresent, BOOL, (DWORD processorFeature))
{
	if (processorFeature == PF_FASTFAIL_AVAILABLE)
	{
		// Force an access violation instead of letting the game __fastfail,
		// so the crash goes through our exception handler and gets logged.
		*reinterpret_cast<volatile __int64*>(0x17) = processorFeature;
	}
	return oIsProcessorFeaturePresent
		? IHOOK_ORIGINAL(IsProcessorFeaturePresent, (processorFeature))
		: IsProcessorFeaturePresent(processorFeature);
}

bool Protection::ReadP2PPacket(uintptr_t thisptr, void* pub_dest, unsigned int cub_dest, unsigned int* cub_msg_size, unsigned __int64* steam_id_remote, int n_channel) {

	const auto original = reinterpret_cast<tReadP2PPacket>(GetOriginalSteamPtr(STEAMAPI_NETWORKING, STEAMAPI_NETWORKING_READP2PPACKET));
	if (!original)
	{
		return false;
	}

	const bool result = original(thisptr, pub_dest, cub_dest, cub_msg_size, steam_id_remote, n_channel);

	if (!result || !pub_dest || !cub_msg_size || *cub_msg_size <= 5)
	{
		return result;
	}

	switch (static_cast<const char*>(pub_dest)[5]) // game instant-message type
	{
	case 101: // cbuf
	case 109: // cbuf
	{
		static std::atomic<bool> noted{ false };
		t7::note_first(noted, "network: dropped a console-command Steam P2P packet (always refused; "
			"first this session)");
		return false;
	}
	case 102: // join request
	{
		static std::atomic<bool> noted{ false };
		t7::note_first(noted, "network: dropped a Steam P2P join request (always refused; "
			"first this session)");
		return false;
	}
	case 104: // info request
		if (IsFriendsOnly && (!steam_id_remote || !IsFriendByXUIDUncached(*steam_id_remote)))
		{
			static std::atomic<bool> noted{ false };
			t7::note_first(noted, "network: ignored a Steam P2P info request from a non-friend - "
				"\"Only friends can join my lobby\" is on (first this session)");
			return false;
		}
		break;
	default:
		break;
	}

	return result;
}

const char* Protection::GetUsernamePtr(INT64 a)
{
	return CustomName;
}

namespace
{
	unsigned __int64 next_update_friendslist_time = 0;
	std::unordered_set<__int64> friends_set;
	SRWLOCK friends_lock = SRWLOCK_INIT;
}

// "Uncached" is relative: the list is refreshed at most every 30 seconds and
// only while in the UI level, because walking huge friend lists can hitch.
// Callers come from both the game and Steam networking threads, hence the lock.
bool Protection::IsFriendByXUIDUncached(__int64 xuid)
{
	const t7::ExclusiveLock lock(friends_lock);

	auto isteamfriends = *(__int64*)STEAMAPI_FRIENDS;
	if (GetTickCount64() < next_update_friendslist_time || !(*(char*)OFF_s_runningUILevel) || !isteamfriends)
	{
		return friends_set.contains(xuid);
	}

	auto fn_GetFriendCount = *(__int64*)(*(__int64*)isteamfriends + 0x18);
	int num_friends = ((int(__fastcall*)(__int64, int))fn_GetFriendCount)(isteamfriends, 4);

	friends_set.clear();

	// GetFriendByIndex must have been different in the api they used back then
	auto fn_GetFriendByIndex = *(__int64*)(*(__int64*)isteamfriends + 0x20);
	for (int i = 0; i < num_friends; i++)
	{
		__int64 out_friend = 0;
		((void(__fastcall*)(__int64, __int64&, int, int))fn_GetFriendByIndex)(isteamfriends, out_friend, i, 4);
		if (out_friend)
		{
			friends_set.insert(out_friend);
		}
	}

	next_update_friendslist_time = GetTickCount64() + 30 * 1000;
	return friends_set.contains(xuid);
}

namespace
{
	bool IsModeContentFilePresent(INT32 appId)
	{
		const wchar_t* contentFile = nullptr;
		switch (appId)
		{
		case 366840:
			contentFile = L"cp_common.xpak";
			break;
		case 366841:
			contentFile = L"mp_common.xpak";
			break;
		case 366842:
			contentFile = L"zm_common.xpak";
			break;
		default:
			return true;
		}

		wchar_t executablePath[MAX_PATH]{};
		const auto pathLength = GetModuleFileNameW(nullptr, executablePath, MAX_PATH);
		if (pathLength == 0 || pathLength >= MAX_PATH)
		{
			return false;
		}

		std::error_code error;
		const auto path = std::filesystem::path(executablePath).parent_path() / L"zone" / contentFile;
		return std::filesystem::is_regular_file(path, error);
	}
}

namespace
{
	// Steam's ownership answers (and the file-system check behind the first)
	// never change during a session, so each app id is resolved once.
	std::unordered_map<INT32, bool> installedDlcContent;
	std::unordered_map<INT32, bool> subscribedAppContent;
	// Steam calls these from more than one thread, and an unordered_map is not
	// safe to insert into while another thread looks in it.
	SRWLOCK steam_cache_lock = SRWLOCK_INIT;

	// The cached answer for `key`, if there is one.
	bool cachedAnswer(const std::unordered_map<INT32, bool>& cache, INT32 key, bool& answer)
	{
		const t7::SharedLock lock(steam_cache_lock);
		const auto found = cache.find(key);
		if (found == cache.end())
		{
			return false;
		}
		answer = found->second;
		return true;
	}

	void rememberAnswer(std::unordered_map<INT32, bool>& cache, INT32 key, bool answer)
	{
		const t7::ExclusiveLock lock(steam_cache_lock);
		cache.emplace(key, answer);
	}
}

bool Protection::GetOwnsContent(INT64 _interface, INT32 itemid)
{
	if (bool cached = false; cachedAnswer(installedDlcContent, itemid, cached))
	{
		return cached;
	}

	const auto steamReportsInstalled = ((bool(__fastcall*)(INT64, INT32))GetOriginalSteamPtr(
		STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT))(_interface, itemid);
	const bool owned = steamReportsInstalled && IsModeContentFilePresent(itemid);
	rememberAnswer(installedDlcContent, itemid, owned);
	return owned;
}

bool Protection::GetOwnsContent2(INT64 _interface, INT32 itemid)
{
	if (bool cached = false; cachedAnswer(subscribedAppContent, itemid, cached))
	{
		return cached;
	}

	const bool owned = ((bool(__fastcall*)(INT64, INT32))GetOriginalSteamPtr(
		STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT2))(_interface, itemid);
	rememberAnswer(subscribedAppContent, itemid, owned);
	return owned;
}

bool Protection::IsVacBanned(INT64 a)
{
	return false;
}

namespace
{
	struct download_progress
	{
		__int64 downloaded = 0;
		__int64 total = 0;
		unsigned __int64 next_refresh = 0;
	};

	std::unordered_map<INT32, download_progress> downloadProgress;
	SRWLOCK download_progress_lock = SRWLOCK_INIT;
}

// Steam's DLC download progress query is slow; refresh each app at most every
// five minutes and serve the cached numbers in between.
void Protection::GetDlcDownloadProgress(INT64 api, INT32 appId, INT64* downloaded, INT64* total)
{
	constexpr unsigned __int64 RefreshIntervalMs = 5 * 60 * 1000;
	if (!downloaded || !total)
	{
		return;
	}

	const auto now = GetTickCount64();
	{
		const t7::ExclusiveLock lock(download_progress_lock);
		auto& entry = downloadProgress[appId];
		if (entry.next_refresh && now < entry.next_refresh)
		{
			*downloaded = entry.downloaded;
			*total = entry.total;
			return;
		}
		entry.next_refresh = now + RefreshIntervalMs;
	}

	// Steam is asked outside the lock: it is the slow part.
	const auto original = reinterpret_cast<void(__fastcall*)(INT64, INT32, INT64*, INT64*)>(
		GetOriginalSteamPtr(STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_GET_DLC_DOWNLOAD_PROGRESS));
	if (!original)
	{
		return;
	}
	original(api, appId, downloaded, total);

	const t7::ExclusiveLock lock(download_progress_lock);
	auto& entry = downloadProgress[appId];
	entry.downloaded = *downloaded;
	entry.total = *total;
}

static bool IsXuidInCurrentLobby(__int64 xuid)
{
	const LobbyType sessionType = Protection::LobbySession_GetControllingLobbySession(LOBBY_MODULE_CLIENT)
		? LOBBY_TYPE_GAME
		: LOBBY_TYPE_PRIVATE;

	const auto session = Protection::LobbySession_GetSession(sessionType);
	if (!session)
	{
		return false;
	}

	for (int i = 0; i < 18; i++)
	{
		const auto client = Protection::LobbySession_GetClientByClientNum(session, i);
		if (client && client->activeClient && client->activeClient->fixedClientInfo.xuid == xuid)
		{
			return true;
		}
	}
	return false;
}

// Neutralises formatting/markup sequences that the game's UI would interpret
// (colour codes, printf specifiers, model string replacements, localisation
// tokens) and any non-printable bytes.
static void SanitizeChatMessage(char* msg, std::size_t capacity)
{
	for (std::size_t i = 0; i < capacity && msg[i]; i++)
	{
		const unsigned char c = static_cast<unsigned char>(msg[i]);
		const char next = (i + 1 < capacity) ? msg[i + 1] : '\0';

		if (c == '^' || c == '%' || c < 0x20 || c > 126 ||
			(c == '$' && next == '(') ||
			(c == '[' && next == '{'))
		{
			msg[i] = '.';
		}
	}
}

__int32 Protection::GetLobbyChatEntry(INT64 api, INT64 csteamidlobby, INT64 chatid, INT64 psteamuserid, INT64 pvdata, INT64 cubdata, INT64 chatentrytype)
{
	const auto original = reinterpret_cast<int(__fastcall*)(INT64, INT64, INT64, INT64, INT64, INT64, INT64)>(
		GetOriginalSteamPtr(STEAMAPI_MATCHMAKING, STEAMAPI_MATCHMAKING_GETLOBBYCHATENTRY));
	if (!original)
	{
		return 0;
	}

	// Always call through so Steam's queue is pumped.
	const auto result = original(api, csteamidlobby, chatid, psteamuserid, pvdata, cubdata, chatentrytype);

	if (!psteamuserid || !IsXuidInCurrentLobby(*(__int64*)psteamuserid))
	{
		return 0; // user isnt in our bo3 lobby and thus cannot chat with us
	}

	if (result > 0 && pvdata && chatentrytype && *(__int32*)(chatentrytype))
	{
		const auto capacity = static_cast<std::size_t>(std::min<INT64>(result, cubdata > 0 ? cubdata : result));
		SanitizeChatMessage(reinterpret_cast<char*>(pvdata), capacity);
	}

	return result;
}

__int64 Protection::CreateLobby(INT64 api, __int32 lobbyCreateType, __int32 maxplayers)
{
	return ((__int64(__fastcall*)(INT64, INT64, INT64))GetOriginalSteamPtr(STEAMAPI_MATCHMAKING, STEAMAPI_MATCHMAKING_CREATELOBBY))(api, 1, maxplayers);
}

const char* Protection::GetUsernameXUIDPtr(INT64 a, INT64 b)
{
	if (b == **(__int64**)s_playerData_ptr)
	{
		return CustomName;
	}
	return ((char* (__fastcall*)(INT64, INT64))GetOriginalSteamPtr(STEAMAPI_STEAMUSER, STEAMAPI_STEAMUSER_VT_NAMEBYXUID))(a, b);
}

__int32 Protection::CL_SwitchState_Idle_Update(INT64 sw)
{
	const char* mode = Com_SessionMode_GetModeName();
	if (!mode || strcmp(mode, "CP"))
	{
		return 0;
	}
	return ((__int32(__fastcall*)(__int64))REBASE(0x131E350))(sw);
}

void Protection::SetNetworkPassword(__int64 pass)
{
	Protection::PrivatePassword[0] = Protection::PrivatePassword[1];
	Protection::PrivatePassword[1] = pass;
	Protection::PrivatePassword[2] = GetTickCount64();
}

bool Protection::IsBadReadPtr(void* p)
{
	constexpr DWORD Readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
		PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

	MEMORY_BASIC_INFORMATION mbi{};
	if (!::VirtualQuery(p, &mbi, sizeof(mbi)))
	{
		return true;
	}
	return !(mbi.Protect & Readable) || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS));
}

std::unordered_map<__int64, std::unordered_map<int, __int64>> Protection::SteamHAPIHooks;
void Protection::RecordSteamAPIPointer(__int64 hLibrary, int vPointerIndex, void* CallFuncReplace)
{
	const auto steamLibrary = *(INT64*)hLibrary;
	INT64* const slot = *(INT64**)steamLibrary + vPointerIndex;

	// Remember what the slot holds so the original can still be called (and
	// restored on unload). A slot that already holds the detour was swapped
	// before: its saved original is kept, never replaced by the detour itself.
	if (*slot == reinterpret_cast<INT64>(CallFuncReplace))
	{
		return;
	}
	SteamHAPIHooks[hLibrary][vPointerIndex] = *slot;
}

void Protection::SwapSteamAPIPointer(__int64 hLibrary, int vPointerIndex, void* CallFuncReplace)
{
	const auto steamLibrary = *(INT64*)hLibrary;
	INT64* const slot = *(INT64**)steamLibrary + vPointerIndex;

	// Only once RecordSteamAPIPointer has saved the original: without it the
	// detour would have nothing to call through to.
	if (*slot == reinterpret_cast<INT64>(CallFuncReplace) ||
		!GetOriginalSteamPtr(hLibrary, vPointerIndex))
	{
		return;
	}
	t7::patch_value(reinterpret_cast<std::uintptr_t>(slot), CallFuncReplace);
}

void Protection::RestoreSteamAPIPointer(__int64 hLibrary, int vPointerIndex)
{
	const INT64 original = GetOriginalSteamPtr(hLibrary, vPointerIndex);
	if (!original)
	{
		return;
	}

	INT64* const slot = *(INT64**)*(INT64*)hLibrary + vPointerIndex;
	t7::patch_value(reinterpret_cast<std::uintptr_t>(slot), original);
}

// Called on every hooked Steam call, so this must not insert into the maps.
INT64 Protection::GetOriginalSteamPtr(__int64 hLibrary, int vtIndex)
{
	const auto library = SteamHAPIHooks.find(hLibrary);
	if (library == SteamHAPIHooks.end())
	{
		return 0;
	}

	const auto slot = library->second.find(vtIndex);
	return slot == library->second.end() ? 0 : slot->second;
}

// t7patch.conf: simple key=value file next to the game executable, reloaded
// whenever its timestamp changes.

namespace
{
	bool fs_exists(const char* filename)
	{
		std::error_code error;
		return std::filesystem::exists(filename, error) && !error;
	}

	std::string_view trim(std::string_view text)
	{
		const auto first = text.find_first_not_of(" \t\r");
		if (first == std::string_view::npos)
			return {};
		const auto last = text.find_last_not_of(" \t\r");
		return text.substr(first, last - first + 1);
	}

	// Parses an integer flag. Anything unparsable is treated as "off": it is
	// better to fail open than to leave people unable to disable a setting.
	int parse_flag(std::string_view text)
	{
		text = trim(text);
		int value = 0;
		const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
		return parsed.ec == std::errc{} ? value : 0;
	}

	// The longest prefix of `text` that fits `maxBytes` without cutting a UTF-8
	// sequence in half: a name or password cut mid-character would differ from
	// what the settings window shows, and from what another player typed.
	std::string utf8_prefix(const std::string& text, std::size_t maxBytes)
	{
		if (text.size() <= maxBytes)
		{
			return text;
		}
		std::size_t cut = maxBytes;
		while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
		{
			--cut;
		}
		return text.substr(0, cut);
	}

	struct patch_config
	{
		static constexpr std::size_t MaxPasswordLength = 1023;

		std::string playername = "Unknown Soldier";
		bool isfriendsonly = true;
		bool autoinstallmods = false;
		bool unlockprofile = false;
		// Which parts of a profile write to perform.
		bool unlock_items = true;
		bool unlock_levels = true;
		bool unlock_pro = true;
		bool unlock_bits = true;
		bool unlock_music = true;
		// The calling cards, emblem icons and paintshop layers: ownership
		// flags like the ones above, so they come on with them.
		bool unlock_blackmarket = true;
		// Off by default: both reach far more of the tree than the categories
		// above, and neither is part of what "unlock the items" has always meant.
		bool unlock_camos = false;
		bool unlock_missions = false;
		std::string unlock_custom;
		// Every new value asks for one profile write (the categories above
		// plus unlock_custom, into `statsmode`'s tree). The settings window
		// writes a fresh one per press, the same way gumspin_request works.
		std::string unlock_request;
		// One stat edit: the entries to write, the tree they were written
		// for, and a request value that changes per press. Only these entries
		// are written - none of the categories - and they are not kept and
		// replayed the way unlock_custom is.
		std::string stat_writes;
		std::string stat_mode = "auto";
		std::string stat_request;
		int unlock_level = UNLOCK_WEAPON_LEVEL;
		bool unlock_upload = true;
		int gumspin = 0;
		// Clamped to loot_spin's floor anyway; writing the real one into the
		// file keeps it from describing a pace the patch will not use.
		int gumspin_interval = 1500;
		// Any new value starts the run again, even with the same count: the
		// settings window's Spin button writes a fresh one each press.
		std::string gumspin_request;
		bool statsdump = false;
		// Which session mode's stats tree the stats writer and dump work on:
		// auto, mp, zm or cp (see stats_ddl::Tree).
		std::string statsmode = "auto";
		std::string networkpassword;
		bool exists = false;
		std::filesystem::file_time_type modified{};

		// Returns true when the file appeared, disappeared or was modified
		// since the last call.
		bool update_watcher_time(const char* path)
		{
			const bool did_exist_before = exists;
			std::error_code error;
			exists = fs_exists(path);
			if (!exists)
			{
				return did_exist_before;
			}

			const auto time = std::filesystem::last_write_time(path, error);
			if (error)
			{
				return !did_exist_before;
			}

			const bool changed = !did_exist_before || modified != time;
			modified = time;
			return changed;
		}

		// Written to a side file and moved over the real one, so the reader (the
		// settings window, or this patch's own watcher) sees the old file or
		// the new one, never half of it. A half-written unlock_custom could
		// otherwise be applied, and uploaded, with a truncated value.
		void saveto(const char* path)
		{
			const std::string temporary = std::string(path) + ".tmp";
			{
				std::ofstream outfile(temporary);
				if (!outfile.is_open())
				{
					return;
				}
				outfile << "playername=" << playername << '\n';
				outfile << "isfriendsonly=" << (isfriendsonly ? 1 : 0) << '\n';
				outfile << "autoinstallmods=" << (autoinstallmods ? 1 : 0) << '\n';
				outfile << "unlockprofile=" << (unlockprofile ? 1 : 0) << '\n';
				outfile << "unlock_items=" << (unlock_items ? 1 : 0) << '\n';
				outfile << "unlock_levels=" << (unlock_levels ? 1 : 0) << '\n';
				outfile << "unlock_pro=" << (unlock_pro ? 1 : 0) << '\n';
				outfile << "unlock_bits=" << (unlock_bits ? 1 : 0) << '\n';
				outfile << "unlock_music=" << (unlock_music ? 1 : 0) << '\n';
				outfile << "unlock_camos=" << (unlock_camos ? 1 : 0) << '\n';
				outfile << "unlock_missions=" << (unlock_missions ? 1 : 0) << '\n';
				outfile << "unlock_blackmarket=" << (unlock_blackmarket ? 1 : 0) << '\n';
				outfile << "unlock_custom=" << unlock_custom << '\n';
				outfile << "unlock_request=" << unlock_request << '\n';
				outfile << "stat_writes=" << stat_writes << '\n';
				outfile << "stat_mode=" << stat_mode << '\n';
				outfile << "stat_request=" << stat_request << '\n';
				outfile << "unlock_level=" << unlock_level << '\n';
				outfile << "unlock_upload=" << (unlock_upload ? 1 : 0) << '\n';
				outfile << "gumspin=" << gumspin << '\n';
				outfile << "gumspin_interval=" << gumspin_interval << '\n';
				outfile << "gumspin_request=" << gumspin_request << '\n';
				outfile << "statsdump=" << (statsdump ? 1 : 0) << '\n';
				outfile << "statsmode=" << statsmode << '\n';
				outfile << "networkpassword=" << networkpassword << '\n';
				outfile.close();
				if (!outfile)
				{
					std::remove(temporary.c_str());
					return;
				}
			}
			if (!MoveFileExA(temporary.c_str(), path, MOVEFILE_REPLACE_EXISTING))
			{
				std::remove(temporary.c_str());
				return;
			}
			update_watcher_time(path);
		}

		void loadfrom(const char* path)
		{
			std::ifstream infile(path);
			std::string line;
			while (infile.is_open() && std::getline(infile, line))
			{
				if (!line.empty() && line.back() == '\r')
				{
					line.pop_back();
				}

				const auto sep = line.find('=');
				if (sep == std::string::npos)
				{
					continue;
				}

				const std::string key(trim(std::string_view(line).substr(0, sep)));
				std::string value = line.substr(sep + 1);

				switch (fnv1a(key.c_str()))
				{
				case FNV32("playername"):
					if (!value.empty())
					{
						playername = utf8_prefix(value, sizeof(Protection::CustomName) - 1);
					}
					break;
				case FNV32("isfriendsonly"):
					// Exactly 1, like every other flag and like the settings
					// window, so the switch there shows what this does.
					isfriendsonly = parse_flag(value) == 1;
					break;
				case FNV32("autoinstallmods"):
					autoinstallmods = parse_flag(value) == 1;
					break;
				case FNV32("unlockprofile"):
					unlockprofile = parse_flag(value) == 1;
					break;
				case FNV32("unlock_items"):
					unlock_items = parse_flag(value) == 1;
					break;
				case FNV32("unlock_levels"):
					unlock_levels = parse_flag(value) == 1;
					break;
				case FNV32("unlock_pro"):
					unlock_pro = parse_flag(value) == 1;
					break;
				case FNV32("unlock_bits"):
					unlock_bits = parse_flag(value) == 1;
					break;
				case FNV32("unlock_music"):
					unlock_music = parse_flag(value) == 1;
					break;
				case FNV32("unlock_camos"):
					unlock_camos = parse_flag(value) == 1;
					break;
				case FNV32("unlock_missions"):
					unlock_missions = parse_flag(value) == 1;
					break;
				case FNV32("unlock_blackmarket"):
					unlock_blackmarket = parse_flag(value) == 1;
					break;
				case FNV32("unlock_custom"):
					unlock_custom = value;
					break;
				case FNV32("unlock_request"):
					unlock_request = std::string(trim(value));
					break;
				case FNV32("stat_writes"):
					stat_writes = value;
					break;
				case FNV32("stat_mode"):
				{
					stats_ddl::Tree parsed = stats_ddl::Tree::Auto;
					stats_ddl::ParseTree(trim(value), parsed);
					stat_mode = stats_ddl::TreeName(parsed);
					break;
				}
				case FNV32("stat_request"):
					stat_request = std::string(trim(value));
					break;
				case FNV32("unlock_level"):
					unlock_level = parse_flag(value);
					break;
				case FNV32("unlock_upload"):
					unlock_upload = parse_flag(value) == 1;
					break;
				case FNV32("gumspin"):
					gumspin = parse_flag(value);
					break;
				case FNV32("gumspin_interval"):
					gumspin_interval = parse_flag(value);
					break;
				case FNV32("gumspin_request"):
					gumspin_request = std::string(trim(value));
					break;
				case FNV32("statsdump"):
					statsdump = parse_flag(value) == 1;
					break;
				case FNV32("statsmode"):
				{
					// Anything unrecognised means auto, never a guess at a tree:
					// a write into the wrong tree changes a different stat.
					stats_ddl::Tree parsed = stats_ddl::Tree::Auto;
					stats_ddl::ParseTree(trim(value), parsed);
					statsmode = stats_ddl::TreeName(parsed);
					break;
				}
				case FNV32("networkpassword"):
					networkpassword = utf8_prefix(value, MaxPasswordLength);
					break;
				default:
					break;
				}
			}

			infile.close();
			update_watcher_time(path);
		}
	};

	// A background thread that runs until its stop event is signalled.
	struct worker_thread
	{
		HANDLE thread = nullptr;
		HANDLE stop_event = nullptr;

		void start(LPTHREAD_START_ROUTINE routine)
		{
			if (thread)
			{
				return;
			}
			stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			thread = CreateThread(nullptr, 0, routine, nullptr, 0, nullptr);
		}

		void stop()
		{
			if (!thread)
			{
				return;
			}
			SetEvent(stop_event);
			WaitForSingleObject(thread, 5000);
			CloseHandle(thread);
			CloseHandle(stop_event);
			thread = nullptr;
			stop_event = nullptr;
		}

		// Sleeps up to `ms`; false once the thread has been asked to stop.
		bool wait(DWORD ms) const
		{
			return WaitForSingleObject(stop_event, ms) == WAIT_TIMEOUT;
		}
	};

	patch_config user_config;
	worker_thread config_worker;
	// user_config is touched by the config watcher thread and by start-up, so
	// every read, write and save of it is serialised.
	std::mutex config_mutex;

	void apply_settings()
	{
		SetPlayerName(user_config.playername.c_str());
		SetFriendsOnly(user_config.isfriendsonly);
		SetAutoInstallMods(user_config.autoinstallmods);

		// A non-zero count starts a run; the patch stops by itself when a
		// spend is refused. The config is re-applied on every edit of the file
		// (the settings window saves it for any switch), so a run starts only
		// when the count, the interval or gumspin_request changed: otherwise an
		// unrelated edit would spend divinium again. The settings window's Spin
		// button writes a new gumspin_request each press, so pressing it twice
		// with the same count spins twice.
		//
		// A request counts as handled even when it is refused (nothing captured
		// yet): retrying it on the next unrelated edit would spend divinium the
		// user is no longer expecting to spend.
		static int lastGumspin = 0;
		static int lastGumspinInterval = 0;
		static std::string lastGumspinRequest;
		// These start over every time the DLL is loaded, so the first read of
		// the file is not an edge - it is just whatever the file already held,
		// written for some earlier session. Acting on it would make a fresh
		// injection, or a reload, spend divinium nobody asked it to spend. So
		// the first read is adopted and not acted on; only a change this
		// instance actually sees starts a run.
		static bool gumspinSeen = false;
		const bool firstRead = !gumspinSeen;
		gumspinSeen = true;
		if (firstRead)
		{
			lastGumspin = user_config.gumspin;
			lastGumspinInterval = user_config.gumspin_interval;
			lastGumspinRequest = user_config.gumspin_request;
		}
		else if (user_config.gumspin > 0)
		{
			if (user_config.gumspin != lastGumspin ||
				user_config.gumspin_interval != lastGumspinInterval ||
				user_config.gumspin_request != lastGumspinRequest)
			{
				lastGumspin = user_config.gumspin;
				lastGumspinInterval = user_config.gumspin_interval;
				lastGumspinRequest = user_config.gumspin_request;
				loot_spin::RequestSpins(user_config.gumspin, user_config.gumspin_interval);
			}
		}
		else
		{
			if (lastGumspin > 0)
			{
				loot_spin::RequestSpins(0, user_config.gumspin_interval);   // stops a run
			}
			lastGumspin = 0;
			lastGumspinInterval = 0;
			lastGumspinRequest = user_config.gumspin_request;
		}

		// Which session mode's stats tree the profile write and the dump work on.
		stats_ddl::Tree statsTree = stats_ddl::Tree::Auto;
		stats_ddl::ParseTree(user_config.statsmode, statsTree);
		stats_ddl::TargetTree().store(statsTree);

		// Profile writes, stat edits and dumps follow the same rule as the
		// factory above: they happen when a request is made while this
		// instance is running, never because the file still holds one from an
		// earlier session: otherwise a stat set once would be written again -
		// and uploaded over everything earned since - at every later injection.
		//
		// The first read only records where things stand. After it:
		//   * a new unlock_request, or unlockprofile switched from 0 to 1 (by
		//     hand), writes the profile selection once;
		//   * a new stat_request writes stat_writes once, into stat_mode's tree,
		//     with every category off;
		//   * statsdump switched from 0 to 1 dumps once.
		static bool requestsSeen = false;
		static bool lastUnlockProfile = false;
		static bool lastStatsDump = false;
		static std::string lastUnlockRequest;
		static std::string lastStatRequest;
		const bool firstRequestRead = !requestsSeen;
		requestsSeen = true;

		const bool profileRequested = !firstRequestRead &&
			((user_config.unlockprofile && !lastUnlockProfile) ||
			 (!user_config.unlock_request.empty() && user_config.unlock_request != lastUnlockRequest));
		const bool statRequested = !firstRequestRead &&
			!user_config.stat_request.empty() && user_config.stat_request != lastStatRequest;
		const bool dumpRequested = !firstRequestRead && user_config.statsdump && !lastStatsDump;
		lastUnlockProfile = user_config.unlockprofile;
		lastUnlockRequest = user_config.unlock_request;
		lastStatRequest = user_config.stat_request;
		lastStatsDump = user_config.statsdump;

#if T7_STATS_DUMP_ENABLED
		if (dumpRequested)
		{
			stats_editor::Request(stats_editor::Mode::Full);
		}
#else
		(void)dumpRequested;
#endif

		// Queued here, performed on a game thread: see stats_unlock.
		if (profileRequested)
		{
			stats_unlock::Selection selection;
			selection.items = user_config.unlock_items;
			selection.levels = user_config.unlock_levels;
			selection.pro = user_config.unlock_pro;
			selection.bits = user_config.unlock_bits;
			selection.music = user_config.unlock_music;
			selection.camos = user_config.unlock_camos;
			selection.missions = user_config.unlock_missions;
			selection.blackmarket = user_config.unlock_blackmarket;
			selection.custom = user_config.unlock_custom;
			selection.weaponLevel = user_config.unlock_level;
			selection.upload = user_config.unlock_upload;
			selection.tree = statsTree;
			stats_unlock::Request(selection);
		}
		if (statRequested)
		{
			stats_unlock::Selection selection;
			selection.items = selection.levels = selection.pro = false;
			selection.bits = selection.music = false;
			selection.camos = selection.missions = selection.blackmarket = false;
			selection.custom = user_config.stat_writes;
			selection.upload = user_config.unlock_upload;
			stats_ddl::Tree statTree = stats_ddl::Tree::Auto;
			stats_ddl::ParseTree(user_config.stat_mode, statTree);
			selection.tree = statTree;
			stats_unlock::Request(selection);
		}
		SetNetworkPassword(user_config.networkpassword.c_str());
	}

	DWORD WINAPI MainThread(LPVOID)
	{
		// Seeds the game's invite/join nonce. What this slot is, read off the
		// September 2026 dump: five instructions reference it, four `inc` it and
		// one reads it, all inside the invite/join paths (around February RVAs
		// 0x1E19C22 in LiveInvites_AcceptInvite and 0x1E7205D / 0x1E720B4 in
		// LiveInvites_JoinMessageAction). The read is the check that matters:
		//
		//   mov eax, [thisField]
		//   cmp [msg + 4], eax      ; the peer's message must echo it
		//   jne  reject
		//
		// so it is a token an incoming invite has to match, bumped after each
		// use. Seeding it randomly is what makes the token unguessable, which is
		// why this write exists at all.
		//
		// A full 32-bit draw from a real entropy source, not std::rand(), which
		// on MinGW yields only 15 bits (32768 values, brute-forceable). Nothing bounds or indexes with this value (the only use
		// is the equality test above), and `inc` wrapping is harmless to an
		// equality check, so full width is safe as well as stronger.
		std::random_device entropy;
		const std::uint32_t sessionValue =
			(static_cast<std::uint32_t>(entropy()) << 16) ^ static_cast<std::uint32_t>(entropy());
		*(__int32*)OFFSET(0x11250898) = static_cast<std::int32_t>(sessionValue);

		// Wake once a second to keep the Arxan bypass alive and pick up config
		// edits, until Unload() signals the stop event.
		while (config_worker.wait(1000))
		{
			arxan_bypass::maintain();
			const std::lock_guard<std::mutex> lock(config_mutex);
			if (user_config.update_watcher_time(PATCH_CONFIG_LOCATION))
			{
				user_config.loadfrom(PATCH_CONFIG_LOCATION);
				apply_settings();
			}
		}

		return 0;
	}

	// Guards the early password read only, so it happens once per module even
	// if RunPatching() is entered twice. install()'s own full settings load is
	// not gated by this - it always runs.
	std::atomic<bool> settings_loaded{ false };

	void load_settings_initial()
	{
		const std::lock_guard<std::mutex> lock(config_mutex);
		if (!fs_exists(PATCH_CONFIG_LOCATION))
		{
			user_config.saveto(PATCH_CONFIG_LOCATION);
		}
		else
		{
			user_config.loadfrom(PATCH_CONFIG_LOCATION);
		}
		apply_settings();
	}
}

// The hooks XOR the network password into every packet checksum (see
// Sys_ChecksumCopy in Hooks.cpp) and read it on their very first call, but it
// is a static that starts at zero in a freshly loaded module, so it has to be
// loaded before the hooks go live.
//
// Only the password: the rest of apply_settings() calls SetPlayerName, which
// writes into the game's own name buffers at pUserData/pNameBuffer, and queues
// a stats write, none of which is safe before the hooks and the rest of
// install() exist. The full load stays at the end of install().
void Protection::load_network_password_early()
{
	if (settings_loaded.exchange(true))
		return;

	const std::lock_guard<std::mutex> lock(config_mutex);
	if (fs_exists(PATCH_CONFIG_LOCATION))
	{
		user_config.loadfrom(PATCH_CONFIG_LOCATION);
	}
	::SetNetworkPassword(user_config.networkpassword.c_str());
}

namespace
{
	constexpr __int32 DroppedMessageType = 0xFF;
	constexpr std::size_t LobbyMsgCopySize = 0x44;

	// Copies the in-flight LobbyMsg so inspection does not consume it.
	void SnapshotLobbyMsg(__int64 lobbyMsg)
	{
		memset(Protection::requestOut, 0, sizeof(Protection::requestOut));
		memset(Protection::lobbyMsgCpy, 0, sizeof(Protection::lobbyMsgCpy));
		memcpy(Protection::lobbyMsgCpy, reinterpret_cast<const void*>(lobbyMsg), LobbyMsgCopySize);
	}

	void DropPacket(__int32* lobbyMsgTypePtr, __int64)
	{
		*lobbyMsgTypePtr = DroppedMessageType;
	}

	// Runs one of the MSG_*_Inspect parsers; any non-zero result (malformed
	// packet or overflow attempt) drops the message.
	template <int (*Inspect)(char*, char*)>
	void InspectOrDrop(__int32* lobbyMsgTypePtr, __int64 lobbyMsg)
	{
		SnapshotLobbyMsg(lobbyMsg);
		if (Inspect(Protection::requestOut, Protection::lobbyMsgCpy))
		{
			*lobbyMsgTypePtr = DroppedMessageType;
		}
	}

	// A host heartbeat carries at most 18 nominees; a 19th array element is an
	// overflow attempt.
	void InspectHostHeartbeat(__int32* lobbyMsgTypePtr, __int64 lobbyMsg)
	{
		SnapshotLobbyMsg(lobbyMsg);
		void* msg = Protection::lobbyMsgCpy;
		auto* scratch = reinterpret_cast<__int32*>(Protection::requestOut);

		const bool packageOK =
			Protection::LobbyMsgRW_PackageInt(msg, "heartbeatnum", scratch) &&
			Protection::LobbyMsgRW_PackageInt(msg, "lobbytype", scratch) &&
			Protection::LobbyMsgRW_PackageInt(msg, "lasthosttimems", scratch);
		if (!packageOK)
		{
			return;
		}

		Protection::LobbyMsgRW_PackageArrayStart(msg, "nomineelist");

		unsigned __int64 xuidValue = 1;
		for (int i = 0; i < 18; i++)
		{
			if (!Protection::LobbyMsgRW_PackageElement(msg, true) ||
				!Protection::LobbyMsgRW_PackageXuid(msg, "xuid", &xuidValue))
			{
				return;
			}
		}

		if (Protection::LobbyMsgRW_PackageElement(msg, true))
		{
			*lobbyMsgTypePtr = DroppedMessageType;
		}
	}
}

namespace
{
	__int64 old_IsProcessorFeaturePresent = 0;

	// A Steam interface method we replace. install() swaps `detour` in and
	// uninstall() puts the remembered original back, so both walk this one list.
	struct SteamHook
	{
		__int64 library;
		int vtableIndex;
		void* detour;
	};

	// Built on demand: the interface addresses depend on the loaded image.
	std::array<SteamHook, 9> SteamHooks()
	{
		const auto detour = [](auto* function) { return reinterpret_cast<void*>(function); };
		return { {
			{ STEAMAPI_STEAMUSER,   STEAMAPI_STEAMUSER_GETUSERNAME,                  detour(Protection::GetUsernamePtr) },
			{ STEAMAPI_STEAMUSER,   STEAMAPI_STEAMUSER_VT_NAMEBYXUID,                detour(Protection::GetUsernameXUIDPtr) },
			{ STEAMAPI_INTERFACE,   STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT,           detour(Protection::GetOwnsContent) },
			{ STEAMAPI_INTERFACE,   STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT2,          detour(Protection::GetOwnsContent2) },
			{ STEAMAPI_INTERFACE,   STEAMAPI_INTERFACE_IS_VAC_BANNED,                detour(Protection::IsVacBanned) },
			{ STEAMAPI_INTERFACE,   STEAMAPI_INTERFACE_GET_DLC_DOWNLOAD_PROGRESS,    detour(Protection::GetDlcDownloadProgress) },
			{ STEAMAPI_MATCHMAKING, STEAMAPI_MATCHMAKING_GETLOBBYCHATENTRY,          detour(Protection::GetLobbyChatEntry) },
			{ STEAMAPI_MATCHMAKING, STEAMAPI_MATCHMAKING_CREATELOBBY,                detour(Protection::CreateLobby) },
			{ STEAMAPI_NETWORKING,  STEAMAPI_NETWORKING_READP2PPACKET,               detour(Protection::ReadP2PPacket) },
		} };
	}
}

// Pulled out of install() and called before the hooks are enabled. These are
// plain assignments from fixed addresses, so it is cheap and idempotent - but
// until it has run, every one of these pointers is null, and a hook that fires
// in the meantime calls through it and ends the process.
void Protection::bind_game_functions()
{
	// Resolve the game functions we call directly (each PTR_<name> is its address).
#define T7_BIND(name) name = reinterpret_cast<t##name>(PTR_##name)
	T7_BIND(LobbyMsgRW_PackageInt);
	T7_BIND(LobbyMsgRW_PackageUChar);
	T7_BIND(LobbyMsgRW_PackageString);
	T7_BIND(LobbyMsgRW_PackageXuid);
	T7_BIND(LobbyMsgRW_PackageBool);
	T7_BIND(LobbyMsgRW_PackageUInt);
	T7_BIND(LobbyMsgRW_PackageShort);
	T7_BIND(LobbyMsgRW_PackageUInt64);
	T7_BIND(LobbyMsgRW_PackageArrayStart);
	T7_BIND(LobbyMsgRW_PackageElement);
	T7_BIND(LobbyMsgRW_PackageGlob);
	T7_BIND(MsgMutableClientInfo_Package);
	T7_BIND(dwInstantHandleLobbyMessage);
	T7_BIND(LobbyMsgRW_PackageFloat);
	T7_BIND(MSG_ReadData);
	T7_BIND(LobbyMsgRW_PrepReadData);
	T7_BIND(I_stricmp);
	T7_BIND(LobbySession_GetControllingLobbySession);
	T7_BIND(LobbySession_GetSession);
	T7_BIND(LobbySession_GetClientByClientNum);
	T7_BIND(Cbuf_AddText);
#undef T7_BIND
}

void Protection::install()
{
	// Normally already done by RunPatching() before the hooks went live. Kept
	// here so install() remains correct on its own.
	bind_game_functions();

	// No SetNetworkPassword(0) here: the password is loaded before the hooks
	// go live, and zeroing it here would throw it away.

	if (*CustomName)
	{
		const std::size_t nameSize = strlen(CustomName) + 1;
		memcpy((void*)REBASE(0x15E84638), CustomName, nameSize);
		memcpy((void*)PTR_Name1, CustomName, nameSize);
		memcpy((void*)PTR_Name2, CustomName, nameSize);
		if (!IsBadReadPtr((VOID*)s_playerData_ptr))
		{
			if (const INT64 playerData = *(INT64*)s_playerData_ptr)
			{
				char* const name = reinterpret_cast<char*>(playerData + 0x8);
				memset(name, 0, sizeof(CustomName));
				memcpy(name, CustomName, nameSize);
			}
		}
	}

	IHOOK_INSTALL(IsProcessorFeaturePresent, GetModuleHandleA(nullptr));
	old_IsProcessorFeaturePresent = oIsProcessorFeaturePresent
		? reinterpret_cast<__int64>(oIsProcessorFeaturePresent)
		: reinterpret_cast<__int64>(&IsProcessorFeaturePresent);

	// Two passes. The detours look their originals up in SteamHAPIHooks on
	// every call, without a lock, and Steam calls them from its own threads.
	// Inserting into the map while an earlier swap was already live could
	// rehash it under one of those lookups; recording every original first
	// means the map is complete, and never written again, before the first
	// detour can run.
	const auto steamHooks = SteamHooks();
	for (const auto& hook : steamHooks)
	{
		RecordSteamAPIPointer(hook.library, hook.vtableIndex, hook.detour);
	}
	for (const auto& hook : steamHooks)
	{
		SwapSteamAPIPointer(hook.library, hook.vtableIndex, hook.detour);
	}

	*(__int64*)PTR_UpdatePreloadIdleFN = (INT64)CL_SwitchState_Idle_Update;

	// Lobby message inspectors, keyed by MsgType. Each runs on a *copy* of the
	// message so the real read cursor is untouched; setting the type to 0xFF
	// makes the game drop the message.
	handle_packet_callbacks[MESSAGE_TYPE_JOIN_LOBBY] = InspectOrDrop<MSG_JoinParty_Package_Inspect>;
	handle_packet_callbacks[MESSAGE_TYPE_LOBBY_STATE_PRIVATE] = InspectOrDrop<MSG_LobbyState_Package_Inspect>;
	handle_packet_callbacks[MESSAGE_TYPE_LOBBY_STATE_GAME] = InspectOrDrop<MSG_LobbyStateGame_Package_Inspect>;
	handle_packet_callbacks[MESSAGE_TYPE_LOBBY_HOST_HEARTBEAT] = InspectHostHeartbeat;

	// Always dropped.
	handle_packet_callbacks[MESSAGE_TYPE_LOBBY_MODIFIED_STATS] = DropPacket;
	handle_packet_callbacks[MESSAGE_TYPE_VOICE_PACKET] = DropPacket;
	handle_packet_callbacks[MESSAGE_TYPE_SERVERLIST_INFO] = DropPacket;
	handle_packet_callbacks[MESSAGE_TYPE_PEER_TO_PEER_CONNECTIVITY_TEST] = DropPacket;
	handle_packet_callbacks[MESSAGE_TYPE_PEER_TO_PEER_INFO] = DropPacket;

	Protection::Old_lobbymsgprints = *(__int64*)PTR_lobbymsgprints;
	*(__int64*)PTR_lobbymsgprints = 0xFFEEDDCC44332212;
	Protection::CachedRetnAddy = PTR_saveLobbyMsgExceptAddy;

	// Call create lobby again
	((void(__fastcall*)(__int64))REBASE(0x1EA6010))(REBASE(0x113A4A60));

	INT64 ptrDvar = *(INT64*)(REBASE(0x1686ED20));
	*(DWORD*)(ptrDvar + 0x18) = 0; // clear flags

	Dvar_SetFromStringByName("ui_error_callstack_ship", "1", true);

	ptrDvar = *(INT64*)(REBASE(0xA0378B8));
	*(DWORD*)(ptrDvar + 0x18) = 0; // clear flags

	Dvar_SetFromStringByName("g_allowvote", "0", true);

	Dvar_SetFromStringByName("maxvoicepacketsperframe", "0", true);

	load_settings_initial();
	config_worker.start(MainThread);
}

void Protection::stop_background_tasks()
{
	config_worker.stop();
}

void Protection::uninstall()
{
	stop_background_tasks();
	*(__int64*)PTR_lobbymsgprints = Protection::Old_lobbymsgprints;
	SetNetworkPassword(0);
	if (old_IsProcessorFeaturePresent)
	{
		Iat_hook_::detour_iat_ptr("IsProcessorFeaturePresent", (void*)old_IsProcessorFeaturePresent);
	}

	for (const auto& hook : SteamHooks())
	{
		RestoreSteamAPIPointer(hook.library, hook.vtableIndex);
	}

	*(__int64*)PTR_UpdatePreloadIdleFN = REBASE(0x131E350);
}

char Protection::requestOut[0x20000]{};
char Protection::lobbyMsgCpy[0x50]{};
// Claimed for the duration of one inspection so the shared snapshot buffers
// above are never written by two faulting threads at once. Non-blocking: see
// InspectLM.
static std::atomic_flag g_inspecting = ATOMIC_FLAG_INIT;
// Runs on the faulting thread when the game dereferences the poisoned
// lobbymsgprints dvar pointer (0xFFEEDDCC44332212) while reading a lobby
// message. The message being parsed sits on that thread's stack.
void Protection::InspectLM(PEXCEPTION_RECORD, PCONTEXT ContextRecord)
{
	const __int64 retnAddy = *(__int64*)(ContextRecord->Rsp + 0x28);

	// we expect a very specific return addy to operate on
	if (retnAddy == CachedRetnAddy)
	{
		const __int64 ctxSuperRsp = ContextRecord->Rsp + 0x30; // calc old Rsp
		const __int64 lobbyMsg = (ctxSuperRsp + 0x88 - 0x58); // lobby message is on the stack (its a LEA)
		auto* lobbyMsgTypePtr = reinterpret_cast<__int32*>(lobbyMsg + offsetof(LobbyMsg, msgType));
		const __int32 lobbyMsgType = *lobbyMsgTypePtr;

		if (lobbyMsgType >= 0 && lobbyMsgType < static_cast<__int32>(std::size(handle_packet_callbacks)))
		{
			if (const auto inspector = handle_packet_callbacks[lobbyMsgType])
			{
				// The inspectors share requestOut/lobbyMsgCpy. If two threads
				// ever fault into here at once, a blocking lock inside an
				// exception handler could deadlock, so this is a non-blocking
				// claim instead: the loser skips inspection and the message
				// passes through un-inspected (the same as a type with no
				// inspector), which is safe - it only forgoes the extra drop,
				// never corrupts a shared buffer mid-parse. In the common case
				// (lobby parsing on one thread) the flag is always free.
				if (!g_inspecting.test_and_set(std::memory_order_acquire))
				{
					inspector(lobbyMsgTypePtr, lobbyMsg);
					g_inspecting.clear(std::memory_order_release);
				}
			}
		}
	}

	// Resume with the real dvar pointer so the faulting instruction succeeds.
	ContextRecord->Rcx = Protection::Old_lobbymsgprints;
	ContextRecord->Rbx = Protection::Old_lobbymsgprints;
}

int Protection::MSG_JoinParty_Package_Inspect(char* _this, char* lobbyMsg)
{
	BOOL packageOK =
		LobbyMsgRW_PackageInt(lobbyMsg, "targetlobby", (__int32*)_this)
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(sourcelobby), (__int32*)(_this + 4))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(jointype), (__int32*)(_this + 8))
		&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(probedxuid), (unsigned __int64*)(_this + 16))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(playlistid), (__int32*)(_this + 612))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(playlistver), (__int32*)(_this + 616))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(ffotdver), (__int32*)(_this + 620))
		&& LobbyMsgRW_PackageShort(lobbyMsg, STR(networkmode), (__int16*)(_this + 624))
		&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(netchecksum), (unsigned __int32*)(_this + 628))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(protocol), (__int32*)(_this + 632))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(changelist), (__int32*)(_this + 636))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(pingband), (__int32*)(_this + 640))
		&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(dlcbits), (unsigned __int32*)(_this + 644))
		&& LobbyMsgRW_PackageUInt64(lobbyMsg, STR(joinnonce), (unsigned __int64*)(_this + 648));

	for (int i = 0; packageOK && (i < 3); i++)
	{
		packageOK = packageOK && LobbyMsgRW_PackageUChar(lobbyMsg, STR(chunk), (char*)(_this + i + 689));
	}

	packageOK = packageOK &&
		LobbyMsgRW_PackageBool(lobbyMsg, STR(isStarterPack), (char*)(_this + 656))
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(password), (char*)(_this + 657), 0x20)
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(membercount), (__int32*)(_this + 24))
		&& LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(members));

	if (!packageOK)
	{
		return 1;
	}

	if (*(__int32*)(_this + 24) > 18)
	{
		// crash attempt via BoF
		return 2;
	}

	if (LobbyMsgRW_PackageElement(lobbyMsg, *(__int32*)(_this + 24) > 0))
	{
		if (*(__int32*)(_this + 24) <= 0) // this is an element even though the packet claims to have 0 members... BoF attempt!
		{
			// crash attempt via BoF
			return 3;
		}

		for (int i = 0; i < *(__int32*)(_this + 24); i++)
		{
			packageOK = packageOK
				&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(xuid), (unsigned __int64*)(_this + 616))
				&& LobbyMsgRW_PackageUInt64(lobbyMsg, STR(lobbyid), (unsigned __int64*)(_this + 616))
				&& LobbyMsgRW_PackageFloat(lobbyMsg, STR(skillrating), (float*)(_this + 616))
				&& LobbyMsgRW_PackageFloat(lobbyMsg, STR(skillvariance), (float*)(_this + 616))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(pprobation), (unsigned __int32*)(_this + 616))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(aprobation), (unsigned __int32*)(_this + 616));

			if (!packageOK)
			{
				return 4;
			}

			bool expected = (i + 1) < *(__int32*)(_this + 24);
			bool result = LobbyMsgRW_PackageElement(lobbyMsg, expected);
			if (result && !expected)
			{
				return 5; // BoF attempt via package element overflow
			}
		}
	}

	return 0;
}

int Protection::MSG_LobbyState_Package_Inspect(char* __this, char* lobbyMsg)
{
	__int32* _this = (__int32*)__this;

	BOOL packageOK =
		LobbyMsgRW_PackageInt(lobbyMsg, STR(statenum), (__int32*)_this)
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(networkmode), (__int32*)(_this + 1))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(mainmode), (__int32*)(_this + 2))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(partyprivacy), (__int32*)(_this + 3))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(lobbytype), (__int32*)(_this + 4))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(lobbymode), (__int32*)(_this + 5))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(sessionstatus), (__int32*)(_this + 6))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(uiscreen), (__int32*)(_this + 7))
		&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(leaderactivity), (char*)_this + 32)
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(key), (char*)(_this + 9), 0x20)
		&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(leader), (unsigned __int64*)(_this + 9))
		&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(platformsession), (unsigned __int64*)(_this + 10))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(maxclients), (__int32*)(_this + 22))
		&& LobbyMsgRW_PackageBool(lobbyMsg, STR(isadvertised), (char*)_this + 92)
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(clientcount), (__int32*)(_this + 24))
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(sessionid), (char*)(_this + 5320), 0x40)
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(sessioninfo), (char*)(_this + 5336), 0x40)
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(ugcName), (char*)(_this + 5352), 0x20)
		&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(ugcVersion), (unsigned __int32*)(_this + 5360));

	if (!packageOK)
	{
		return 1;
	}

	LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(clientlist));

	if (_this[24] > 18)
	{
		// crash attempt via BoF
		return 2;
	}

	int index = 0;
	bool hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, index < _this[24]);


	while (hasNextElement && index < _this[24])
	{
		__int32 offset = 292 * index;
		__int64 offset2 = (__int64)&_this[offset + 26];

		packageOK = packageOK
			&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(xuid), (unsigned __int64*)(offset2))
			&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(clientNum), (char*)(offset2 + 8))
			&& LobbyMsgRW_PackageString(lobbyMsg, STR(gamertag), (char*)(offset2 + 9), 0x20)
			&& LobbyMsgRW_PackageBool(lobbyMsg, STR(isGuest), (char*)(offset2 + 41))
			&& LobbyMsgRW_PackageUInt64(lobbyMsg, STR(lobbyid), (unsigned __int64*)(offset2 + 48))
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(connectbit), (__int32*)(offset2 + 1108))
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(score), (__int32*)(offset2 + 1104))
			&& LobbyMsgRW_PackageGlob(lobbyMsg, STR(address), (char*)(offset2 + 1113), 37)
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(qport), (__int32*)(offset2 + 56))
			&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(band), (char*)(offset2 + 60))
			&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(netsrc), (unsigned __int32*)(offset2 + 1152))
			&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(joinorder), (unsigned __int32*)(offset2 + 1156))
			&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(dlcBits), (unsigned __int32*)(offset2 + 1160))
			&& MsgMutableClientInfo_Package((char*)(offset2 + 64), lobbyMsg);

		if (!packageOK)
		{
			return 100 + 1;
		}

		index++;
		hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, index < _this[24]);
	}

	if (hasNextElement)
	{
		return 100 + 2; // Crash attempt via BoF and PackElem RO exploit
	}

	packageOK = packageOK
		&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(migratebits), (char*)_this + 21128)
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(lasthosttimems), (__int32*)(_this + 5283));

	if (!packageOK)
	{
		return 3;
	}

	LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(nomineelist));

	__int32 count = 0;
	hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (count < 18));

	while (hasNextElement && (count < 18))
	{
		packageOK = packageOK && LobbyMsgRW_PackageXuid(lobbyMsg, STR(xuid), (unsigned __int64*)(&_this[0x14A4 + (2 * count)]));
		count++;
		hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (count < 18));
	}

	if (hasNextElement)
	{
		return 100 + 3; // crash attempt via PERO nominee
	}

	if (!packageOK)
	{
		return 4;
	}

	return 0;
}

int Protection::MSG_LobbyStateGame_Package_Inspect(char* __this, char* lobbyMsg)
{
	int lspiResult = MSG_LobbyState_Package_Inspect(__this, lobbyMsg);

	if (lspiResult)
	{
		return lspiResult;
	}

	__int32* _this = (__int32*)__this;

	// Two element lists appear twice each, byte-identical bar the error codes
	// they return, so they are read in one place. Each takes the running
	// packageOK and returns 0 to carry on, or the code the caller should return
	// (a bad-packet code, or a PERO/BoF code when the array runs long). A
	// successful list implies packageOK was already true, so the caller passes
	// its own packageOK straight into the next stage.
	//
	// Only the vote list and the pregame client list are shared. The first
	// client list (lobbyMode 0) has a different stride and offsets, so it stays
	// written out below.
	const auto packVoteList = [&](int numVotes, bool packageOK, int badReturn,
		int peroReturn) -> int
	{
		int index = 0;
		bool hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < numVotes));
		while (hasNextElement && (index < numVotes))
		{
			__int64 currentVote = (__int64)(&_this[8 * index + 5398]);
			packageOK = packageOK
				&& LobbyMsgRW_PackageShort(lobbyMsg, STR(itemtype), (__int16*)(currentVote + 8))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(item), (unsigned int*)(currentVote + 12))
				&& LobbyMsgRW_PackageShort(lobbyMsg, STR(itemgroup), (__int16*)(currentVote + 16))
				&& LobbyMsgRW_PackageShort(lobbyMsg, STR(attachment), (__int16*)(currentVote + 20))
				&& LobbyMsgRW_PackageShort(lobbyMsg, STR(votetype), (__int16*)(currentVote + 24))
				&& LobbyMsgRW_PackageXuid(lobbyMsg, STR(votexuid), (unsigned __int64*)(currentVote));

			if (!packageOK)
			{
				return badReturn;
			}

			index++;
			hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < numVotes));
		}
		return hasNextElement ? peroReturn : 0;
	};

	const auto packPregameClientList = [&](bool packageOK, int badReturn,
		int peroReturn) -> int
	{
		LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(clientlist));
		int index = 0;
		bool hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
		while (hasNextElement && (index < 18))
		{
			__int64 currentClient = (__int64)&_this[index + 8 * index + 7131];
			packageOK = packageOK
				&& LobbyMsgRW_PackageInt(lobbyMsg, STR(team), (__int32*)(currentClient))
				&& LobbyMsgRW_PackageInt(lobbyMsg, STR(pregamepos), (__int32*)(currentClient + 4))
				&& LobbyMsgRW_PackageInt(lobbyMsg, STR(pregamestate), (__int32*)(currentClient + 3))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(clvotecount), (unsigned __int32*)(currentClient + 6))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(character), (unsigned __int32*)(currentClient + 7))
				&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(loadout), (unsigned __int32*)(currentClient + 8));

			if (!packageOK)
			{
				return badReturn;
			}

			index++;
			hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
		}
		return hasNextElement ? peroReturn : 0;
	};

	bool packageOK = LobbyMsgRW_PackageInt(lobbyMsg, STR(serverstatus), (__int32*)(_this + 5362));

	if (!packageOK)
	{
		return 11;
	}

	packageOK = packageOK
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(launchnonce), (__int32*)(_this + 5363))
		&& LobbyMsgRW_PackageUInt64(lobbyMsg, STR(matchhashlow), (unsigned __int64*)(_this + 2682))
		&& LobbyMsgRW_PackageUInt64(lobbyMsg, STR(matchhashhigh), (unsigned __int64*)(_this + 2683))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(status), (__int32*)(_this + 5394))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(statusvalue), (__int32*)(_this + 5395))
		&& LobbyMsgRW_PackageInt(lobbyMsg, STR(gamemode), (__int32*)(_this + 5368))
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(gametype), (char*)(_this + 5369), 0x20)
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(map), (char*)(_this + 5377), 0x20)
		&& LobbyMsgRW_PackageString(lobbyMsg, STR(ugcName), (char*)(_this + 5385), 0x20)
		&& LobbyMsgRW_PackageUInt(lobbyMsg, STR(ugcVersion), (unsigned __int32*)(_this + 5393));

	if (!_this[2])
	{
		packageOK = packageOK
			&& LobbyMsgRW_PackageString(lobbyMsg, STR(cpqueuedlevel), (char*)(_this + 7293), 0x20)
			&& LobbyMsgRW_PackageBool(lobbyMsg, STR(movieskipped), (char*)_this + 29204);
	}

	switch (_this[5]) // lobby mode
	{
	case 0:
	{
		LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(clientlist));
		int index = 0;
		bool hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
		while (hasNextElement && (index < 18))
		{
			__int64 currentClient = (__int64)&_this[9 * index];
			packageOK = packageOK
				&& LobbyMsgRW_PackageInt(lobbyMsg, STR(team), (__int32*)(currentClient + 28524))
				&& LobbyMsgRW_PackageInt(lobbyMsg, STR(mapvote), (__int32*)(currentClient + 28528))
				&& LobbyMsgRW_PackageBool(lobbyMsg, STR(readyup), (char*)(currentClient + 28532));

			if (!packageOK)
			{
				return 20 + 1;
			}

			index++;
			hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
		}

		if (hasNextElement)
		{
			// PERO
			return 20 + 2;
		}

		packageOK = packageOK
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(plistid), (__int32*)(_this + 7126))
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(plistcurr), (__int32*)(_this + 7127))
			&& LobbyMsgRW_PackageGlob(lobbyMsg, STR(plistentries), (char*)_this + 28512, 8)
			&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(plistnext), (char*)_this + 28520)
			&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(plistprev), (char*)_this + 28521)
			&& LobbyMsgRW_PackageUChar(lobbyMsg, STR(plistprevcount), (char*)_this + 28522);

		if (!packageOK)
		{
			return 5;
		}
		return 0;
	}

	case 1:
	{
		packageOK = packageOK && LobbyMsgRW_PackageInt(lobbyMsg, STR(votecount), (__int32*)(_this + 5397));
		LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(votes));

		int numVotes = *(__int32*)(_this + 5397);
		if (packageOK && (numVotes > 216))
		{
			// crash attempt via votecount BoF
			return 20 + 6;
		}

		if (const int r = packVoteList(numVotes, packageOK, 6, 20 + 3))
		{
			return r;
		}

		if (const int r = packPregameClientList(packageOK, 7, 20 + 4))
		{
			return r;
		}

		packageOK = packageOK && LobbyMsgRW_PackageInt(lobbyMsg, STR(settingssize), (__int32*)(_this + 7350));

		if ((_this[7350] <= 0) || (_this[7350] > 0xC000))
		{
			// BoF attempt
			return 20 + 5;
		}
		return 0;
	}

	case 3:
	{
		packageOK = packageOK
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(compstate), _this + 5396)
			&& LobbyMsgRW_PackageInt(lobbyMsg, STR(votecount), _this + 5397);

		if (!packageOK)
		{
			return 10;
		}

		const __int32 numVotes = _this[5397];
		if (numVotes > 216)
		{
			return 20 + 7;
		}

		if (const int r = packVoteList(numVotes, packageOK, 8, 20 + 8))
		{
			return r;
		}

		if (const int r = packPregameClientList(packageOK, 9, 20 + 9))
		{
			return r;
		}
		return 0;
	}

	default: // mode 2 and unknown modes carry nothing more to check
		return 0;
	}
}

bool Protection::CheckPendingInfoRequests(__int64 XUID, msg_t* _msg)
{
	// Parse a copy so the caller's read cursor is untouched.
	msg_t cpyMsg;
	memcpy(&cpyMsg, _msg, sizeof(msg_t));

	const unsigned int size = cpyMsg.cursize - cpyMsg.readcount;
	if (size >= 2048u)
	{
		return false;
	}

	char data[2048]{};
	MSG_ReadData(&cpyMsg, data, size);
	if (cpyMsg.overflowed)
	{
		return false;
	}

	LobbyMsg lobby_msg{};
	if (!LobbyMsgRW_PrepReadData(&lobby_msg, data, size))
	{
		return false; // not a lobby message; let the game handle it
	}

	if (lobby_msg.msgType == MESSAGE_TYPE_INFO_RESPONSE)
	{
		// A malformed response is swallowed; a well-formed one is handed on.
		Msg_InfoResponse response{};
		if (const int bad = MSG_InfoResponseSafe(&response, &lobby_msg); !bad)
		{
			dwInstantHandleLobbyMessage(XUID, 0, (char*)_msg);
		}
		else
		{
			// Keyed by which check failed, so a legitimate response this parser
			// misreads shows up as its own line rather than one generic one.
			t7::note_once("info:" + std::to_string(bad), "network: dropped a malformed info response "
				"(check " + std::to_string(bad) + " failed; first this session)");
		}
		return true;
	}

	if (!XUID || XUID == **(__int64**)s_playerData_ptr)
	{
		return false; // local sender
	}

	if (!IsFriendsOnly)
	{
		return false;
	}

	constexpr INT64 userXuidMask = 0xFFFF00000000000;
	constexpr INT64 userXuidBits = 0x110000000000000;
	if ((XUID & userXuidMask) != userXuidBits)
	{
		return false; // server or splitscreen
	}

	// Friends get a response; anyone else is ignored.
	if (IsFriendByXUIDUncached(XUID))
	{
		return false;
	}
	static std::atomic<bool> noted{ false };
	t7::note_first(noted, "network: ignored an info request from a non-friend - "
		"\"Only friends can join my lobby\" is on (first this session)");
	return true;
}

int Protection::MSG_InfoResponseSafe(Msg_InfoResponse* infoResponse, LobbyMsg* lm)
{
	bool packIsOK = LobbyMsgRW_PackageUInt(lm, "nonce", (unsigned __int32*)&infoResponse->nonce)
		&& LobbyMsgRW_PackageInt(lm, "uiscreen", &infoResponse->uiScreen)
		&& LobbyMsgRW_PackageUChar(lm, "nattype", &infoResponse->natType);

	if (!packIsOK)
	{
		return 1;
	}

	LobbyMsgRW_PackageArrayStart(lm, "lobbies");

	bool hasNextElement = LobbyMsgRW_PackageElement(lm, true);
	bool hasNextElement2 = false;
	for (__int32 cResponse = 0; hasNextElement && (cResponse < 2); cResponse++)
	{
		LobbyMsgRW_PackageArrayStart(lm, "lobbies");

		hasNextElement2 = LobbyMsgRW_PackageElement(lm, true);
		for (__int32 i = 0; hasNextElement2 && (i < 2); i++)
		{
			packIsOK = packIsOK && LobbyMsgRW_PackageBool(lm, "valid", &infoResponse->lobby[cResponse].isValid);

			if (!packIsOK)
			{
				return 2;
			}

			if (!infoResponse->lobby[cResponse].isValid)
			{
				hasNextElement2 = LobbyMsgRW_PackageElement(lm, (i < 2));
				continue;
			}

			packIsOK = packIsOK
				&& LobbyMsgRW_PackageXuid(lm, "hostxuid", (unsigned __int64*)&infoResponse->lobby[cResponse].hostXuid)
				&& LobbyMsgRW_PackageString(lm, "hostname", infoResponse->lobby[cResponse].hostName, 32)
				&& LobbyMsgRW_PackageInt(lm, "networkmode", &infoResponse->lobby[cResponse].lobbyParams.networkMode)
				&& LobbyMsgRW_PackageInt(lm, "mainmode", &infoResponse->lobby[cResponse].lobbyParams.mainMode)
				&& LobbyMsgRW_PackageGlob(lm, "secid", (char*)&infoResponse->lobby[cResponse].secId.id, 8)
				&& LobbyMsgRW_PackageGlob(lm, "seckey", infoResponse->lobby[cResponse].secKey.ab, 16)
				&& LobbyMsgRW_PackageGlob(lm, "addrbuff", infoResponse->lobby[cResponse].serializedAdr.addrBuf, 37)
				&& LobbyMsgRW_PackageString(lm, "ugcName", infoResponse->lobby[cResponse].ugcName, 32)
				&& LobbyMsgRW_PackageUInt(lm, "ugcVersion", (unsigned __int32*)&infoResponse->lobby[cResponse].ugcVersion);

			if (!packIsOK)
			{
				return 3;
			}
			hasNextElement2 = LobbyMsgRW_PackageElement(lm, (i < 2));
		}

		if (hasNextElement2)
		{
			return 5;
		}

		hasNextElement = LobbyMsgRW_PackageElement(lm, (cResponse < 2));
	}

	if (hasNextElement || lm->msg.overflowed)
	{
		return 4;
	}

	return 0;
}

void Protection::ExceptHook(PEXCEPTION_RECORD ExceptionRecord, PCONTEXT ContextRecord)
{
	if (static_cast<std::uint64_t>(ContextRecord->Rcx) == 0xFFEEDDCC44332212ull)
	{
		InspectLM(ExceptionRecord, ContextRecord);
		ZwContinue(ContextRecord, false);
		return;
	}

	const auto address = static_cast<INT64>(reinterpret_cast<std::uintptr_t>(ExceptionRecord->ExceptionAddress));

	// Known game crashes: patch up the context, then resume the thread.
	if (address == REBASE(0x22C965C) || address == REBASE(0x22C9676)) // character index crash (from v2.04)
	{
		ContextRecord->Rip = REBASE(0x22C9686);
	}
	else if (address == LuaCrash1)
	{
		ContextRecord->Rip = LuaCrash1Rip;
	}
	else if (address == LuaCrash2) // NULL localised string
	{
		ContextRecord->Rdx = (INT64)UILocalizeDefaultText;
	}
	else if (address == LuaCrash3) // NULL localised string
	{
		ContextRecord->Rsi = (INT64)UILocalizeDefaultText;
	}
	else
	{
		return;
	}

	ZwContinue(ContextRecord, false);
}


namespace Iat_hook_
{
	// Finds the import address table slot for `function` in `module`
	// (defaults to the game executable). Returns nullptr when not imported.
	void** find(const char* function, HMODULE module)
	{
		if (!module)
			module = GetModuleHandleW(nullptr);

		const auto base = reinterpret_cast<std::uintptr_t>(module);
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		if (!function || dos->e_magic != IMAGE_DOS_SIGNATURE)
			return nullptr;

		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
		if (nt->Signature != IMAGE_NT_SIGNATURE)
			return nullptr;

		const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (!directory.VirtualAddress)
			return nullptr;

		for (auto* descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
			 descriptor->Name != 0; ++descriptor)
		{
			if (!descriptor->OriginalFirstThunk || !descriptor->FirstThunk)
				continue; // bound imports without a name table cannot be matched by name

			auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
			auto* slots = reinterpret_cast<void**>(base + descriptor->FirstThunk);
			for (std::size_t index = 0; names[index].u1.AddressOfData != 0; ++index)
			{
				if (IMAGE_SNAP_BY_ORDINAL(names[index].u1.Ordinal))
					continue;

				const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[index].u1.AddressOfData);
				if (!std::strcmp(function, reinterpret_cast<const char*>(byName->Name)))
					return &slots[index];
			}
		}

		return nullptr;
	}

	// Points the IAT slot for `function` at `newfunction`; returns the previous
	// target, or 0 if the import was not found or already hooked.
	uintptr_t detour_iat_ptr(const char* function, void* newfunction, HMODULE module)
	{
		void** func_ptr = find(function, module);
		if (!func_ptr || *func_ptr == newfunction || *func_ptr == nullptr)
			return 0;

		DWORD old_rights = 0;
		if (!VirtualProtect(func_ptr, sizeof(uintptr_t), PAGE_READWRITE, &old_rights))
			return 0;

		const auto ret = reinterpret_cast<uintptr_t>(*func_ptr);
		*func_ptr = newfunction;
		VirtualProtect(func_ptr, sizeof(uintptr_t), old_rights, &old_rights);
		return ret;
	}
}
