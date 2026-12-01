#include "Protection.h"
#include "StatsUnlock.h"
#include "LootSpin.h"
#include "StatsEditor.h"
#include "StatsDdl.h"

#include <mutex>

bool Protection::IsFriendsOnly = false;
bool Protection::IsAutoInstallModsEnabled = false;
bool Protection::IsInjectorlessInstall = true;
bool Protection::IsUnlockAllEnabled = UNLOCK_ALL_DEFAULT;
int Protection::UnlockAllKey = UNLOCK_ALL_DEFAULT_KEY;
int Protection::SpoofGumCount = SPOOF_GUM_COUNT;
int Protection::SpoofItemCount = SPOOF_ITEM_COUNT;
__int64 Protection::PrivatePassword[3] = { 0, 0 };
char Protection::CustomName[16] = { 0 };
Protection::PacketInspector Protection::handle_packet_callbacks[256] = {};
__int64 Protection::Old_lobbymsgprints = 0;
__int64 Protection::CachedRetnAddy = 0;
__int64 Protection::CachedXUID = 0;
// Must be resolved eagerly: Protection::ExceptHook resumes threads through this
// pointer, and it used to be left NULL (turning every handled fault into a
// second, fatal access violation at address 0).
tZwContinue Protection::ZwContinue = reinterpret_cast<tZwContinue>(
    GetProcAddress(GetModuleHandleA("ntdll.dll"), "ZwContinue"));
tI_stricmp Protection::I_stricmp = NULL;
// Substituted for NULL localisation strings in the Lua crash fixes below.
static char EmptyLocalizedText[4] = {};
char* Protection::UILocalizeDefaultText = EmptyLocalizedText;
tLobbyMsgRW_PackageInt Protection::LobbyMsgRW_PackageInt = NULL;
tLobbyMsgRW_PackageUChar Protection::LobbyMsgRW_PackageUChar = NULL;
tLobbyMsgRW_PackageString Protection::LobbyMsgRW_PackageString = NULL;
tLobbyMsgRW_PackageXuid Protection::LobbyMsgRW_PackageXuid = NULL;
tLobbyMsgRW_PackageBool Protection::LobbyMsgRW_PackageBool = NULL;
tLobbyMsgRW_PackageUInt Protection::LobbyMsgRW_PackageUInt = NULL;
tLobbyMsgRW_PackageShort Protection::LobbyMsgRW_PackageShort = NULL;
tLobbyMsgRW_PackageUInt64 Protection::LobbyMsgRW_PackageUInt64 = NULL;
tLobbyMsgRW_PackageArrayStart Protection::LobbyMsgRW_PackageArrayStart = NULL;
tLobbyMsgRW_PackageElement Protection::LobbyMsgRW_PackageElement = NULL;
tLobbyMsgRW_PackageGlob Protection::LobbyMsgRW_PackageGlob = NULL;
tMsgMutableClientInfo_Package Protection::MsgMutableClientInfo_Package = NULL;
tProbeLobbyInfo Protection::ProbeLobbyInfo = NULL;
tdwInstantHandleLobbyMessage Protection::dwInstantHandleLobbyMessage = NULL;
tNET_OutOfBandPrint Protection::NET_OutOfBandPrint = NULL;
tdwCommonAddrToNetadr Protection::dwCommonAddrToNetadr = NULL;
tdwRegisterSecIDAndKey Protection::dwRegisterSecIDAndKey = NULL;
tLobbyMsgRW_PrepWriteMsg Protection::LobbyMsgRW_PrepWriteMsg = NULL;
tLobbyMsgRW_PackageUShort Protection::LobbyMsgRW_PackageUShort = NULL;
tLobbyMsgRW_PackageFloat Protection::LobbyMsgRW_PackageFloat = NULL;
tMSG_Init Protection::MSG_Init = NULL;
tMSG_WriteString Protection::MSG_WriteString = NULL;
tMSG_WriteShort Protection::MSG_WriteShort = NULL;
tMSG_WriteByte Protection::MSG_WriteByte = NULL;
tMSG_WriteData Protection::MSG_WriteData = NULL;
tCom_ControllerIndex_GetLocalClientNum Protection::Com_ControllerIndex_GetLocalClientNum = NULL;
tCom_LocalClient_GetNetworkID Protection::Com_LocalClient_GetNetworkID = NULL;
tNET_OutOfBandData Protection::NET_OutOfBandData = NULL;
tLobbyMsgTransport_SendToAdr Protection::LobbyMsgTransport_SendToAdr = NULL;
tMSG_ReadData Protection::MSG_ReadData = NULL;
tLobbyMsgRW_PrepReadData Protection::LobbyMsgRW_PrepReadData = NULL;
tMSG_InfoResponse Protection::MSG_InfoResponse = NULL;
tLobbyMsgRW_PackageChar Protection::LobbyMsgRW_PackageChar = NULL;
tdwInstantSendMessage Protection::dwInstantSendMessage = NULL;
tLobbySession_GetControllingLobbySession Protection::LobbySession_GetControllingLobbySession = NULL;
tLobbySession_GetSession Protection::LobbySession_GetSession = NULL;
tLobbySession_GetClientByClientNum Protection::LobbySession_GetClientByClientNum = NULL;
tLobbySession_GetClientNetAdrByIndex Protection::LobbySession_GetClientNetAdrByIndex = NULL;
tLobbyJoin_Reserve Protection::LobbyJoin_Reserve = NULL;
tCL_GetConfigString Protection::CL_GetConfigString = NULL;
tCbuf_AddText Protection::Cbuf_AddText = NULL;

EXPORT void SetFriendsOnly(bool isFriendsOnly)
{
    Protection::IsFriendsOnly = isFriendsOnly;
}

EXPORT void SetAutoInstallMods(bool isEnabled)
{
    Protection::IsAutoInstallModsEnabled = isEnabled;
}

EXPORT void SetUnlockAll(bool isEnabled)
{
    Protection::IsUnlockAllEnabled = isEnabled;
}

// Virtual-key code (VK_*) of the in-game "unlock all" toggle; 0 disables it.
EXPORT void SetUnlockAllKey(int virtualKey)
{
    Protection::UnlockAllKey = (virtualKey > 0 && virtualKey <= 0xFF) ? virtualKey : 0;
}

// Clamped to the byte the game stores these quantities in.
EXPORT void SetSpoofCounts(int gumCount, int itemCount)
{
    Protection::SpoofGumCount = gumCount < 0 ? 0 : (gumCount > 255 ? 255 : gumCount);
    Protection::SpoofItemCount = itemCount < 0 ? 0 : (itemCount > 255 ? 255 : itemCount);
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

    if (result && pub_dest && cub_msg_size && *cub_msg_size > 5) {

        char* data = reinterpret_cast<char*>(pub_dest);

        auto game_im = data[5];

        if (game_im == 104) // info request
        {
            if (Protection::IsFriendsOnly && (!steam_id_remote || !Protection::IsFriendByXUIDUncached(*steam_id_remote))) {
                return false;
            }
        }

        if (game_im == 102) // join request
        {
            return false;
        }

        if (game_im == 101 || game_im == 109) // cbuf
        {
            return false;
        }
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

    next_update_friendslist_time = GetTickCount64() + 30 * 1000; // once every 30 seconds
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
}

bool Protection::GetOwnsContent(INT64 _interface, INT32 itemid)
{
    #if SPOOF_OWNERSHIP
        return IsModeContentFilePresent(itemid);
    #endif

    if (const auto cached = installedDlcContent.find(itemid); cached != installedDlcContent.end())
    {
        return cached->second;
    }

    const auto steamReportsInstalled = ((bool(__fastcall*)(INT64, INT32))GetOriginalSteamPtr(
        STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT))(_interface, itemid);
    const bool owned = steamReportsInstalled && IsModeContentFilePresent(itemid);
    installedDlcContent.emplace(itemid, owned);
    return owned;
}

bool Protection::GetOwnsContent2(INT64 _interface, INT32 itemid)
{
    #if SPOOF_OWNERSHIP
        return IsModeContentFilePresent(itemid);
    #endif

    if (const auto cached = subscribedAppContent.find(itemid); cached != subscribedAppContent.end())
    {
        return cached->second;
    }

    const bool owned = ((bool(__fastcall*)(INT64, INT32))GetOriginalSteamPtr(
        STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_CHECK_OWNS_CONTENT2))(_interface, itemid);
    subscribedAppContent.emplace(itemid, owned);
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
}

// Steam's DLC download progress query is slow; refresh each app at most every
// five minutes and serve the cached numbers in between.
void Protection::GetDlcDownloadProgress(INT64 api, INT32 appId, INT64* downloaded, INT64* total)
{
    constexpr unsigned __int64 RefreshIntervalMs = 5 * 60 * 1000;
    const auto now = GetTickCount64();
    auto& entry = downloadProgress[appId];

    if (entry.next_refresh && now < entry.next_refresh)
    {
        *downloaded = entry.downloaded;
        *total = entry.total;
        return;
    }

    entry.next_refresh = now + RefreshIntervalMs;
    const auto original = reinterpret_cast<void(__fastcall*)(INT64, INT32, INT64*, INT64*)>(
        GetOriginalSteamPtr(STEAMAPI_INTERFACE, STEAMAPI_INTERFACE_GET_DLC_DOWNLOAD_PROGRESS));
    if (original)
    {
        original(api, appId, downloaded, total);
    }
    entry.downloaded = *downloaded;
    entry.total = *total;
}

// Returns true if `xuid` is a member of the lobby we are currently in.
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
    if (strcmp(((const char* (__fastcall*)())REBASE(0x20EAD00))(), "CP"))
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
    MEMORY_BASIC_INFORMATION mbi{};
    if (::VirtualQuery(p, &mbi, sizeof(mbi)))
    {
        DWORD mask = (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
        bool b = !(mbi.Protect & mask);
        // check the page is not a guard page
        if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) b = true;

        return b;
    }
    return true;
}

std::unordered_map<__int64, std::unordered_map<int, __int64>> Protection::SteamHAPIHooks;
void Protection::SwapSteamAPIPointer(__int64 hLibrary, int vPointerIndex, void* CallFuncReplace)
{
    const auto steamLibrary = *(INT64*)hLibrary;
    INT64* const slot = *(INT64**)steamLibrary + vPointerIndex;

    // Remember what the slot held so the original can still be called (and
    // restored on unload).
    SteamHAPIHooks[hLibrary][vPointerIndex] = *slot;

    DWORD oldProtection = 0;
    VirtualProtect(slot, sizeof(*slot), PAGE_EXECUTE_READWRITE, &oldProtection);
    *reinterpret_cast<void**>(slot) = CallFuncReplace;
    VirtualProtect(slot, sizeof(*slot), oldProtection, &oldProtection);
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

// ---------------------------------------------------------------------------
// t7patch.conf: simple key=value file next to the game executable, reloaded
// whenever its timestamp changes.
// ---------------------------------------------------------------------------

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

    // Parses a virtual-key code, decimal or 0x-prefixed hex (VK_F10 is 0x79).
    // Anything unparsable disables the hotkey rather than binding a random key.
    int parse_vkey(std::string_view text)
    {
        text = trim(text);
        int base = 10;
        if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        {
            text.remove_prefix(2);
            base = 16;
        }

        int value = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (parsed.ec != std::errc{} || value <= 0 || value > 0xFF)
        {
            return 0;
        }
        return value;
    }

    struct patch_config
    {
        static constexpr std::size_t MaxPasswordLength = 1023;

        std::string playername = "Unknown Soldier";
        bool isfriendsonly = true;
        bool autoinstallmods = false;
        bool unlockall = UNLOCK_ALL_DEFAULT;
        bool unlockprofile = false;
        // Which parts of a profile write to perform.
        bool unlock_items = true;
        bool unlock_levels = true;
        bool unlock_pro = true;
        bool unlock_bits = true;
        bool unlock_music = true;
        std::string unlock_custom;
        int gumcount = SPOOF_GUM_COUNT;
        int itemcount = SPOOF_ITEM_COUNT;
        int unlock_level = UNLOCK_WEAPON_LEVEL;
        bool unlock_upload = true;
        int gumspin = 0;
        int gumspin_interval = 250;
        bool statsdump = false;
        // Which session mode's stats tree the stats writer and dump work on:
        // auto, mp, zm or cp (see stats_ddl::Tree).
        std::string statsmode = "auto";
        int unlockallkey = UNLOCK_ALL_DEFAULT_KEY;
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

        void saveto(const char* path)
        {
            std::ofstream outfile(path);
            if (outfile.is_open())
            {
                outfile << "playername=" << playername << '\n';
                outfile << "isfriendsonly=" << (isfriendsonly ? 1 : 0) << '\n';
                outfile << "autoinstallmods=" << (autoinstallmods ? 1 : 0) << '\n';
                outfile << "unlockall=" << (unlockall ? 1 : 0) << '\n';
                outfile << "unlockallkey=0x" << std::hex << unlockallkey << std::dec << '\n';
                outfile << "unlockprofile=" << (unlockprofile ? 1 : 0) << '\n';
                outfile << "unlock_items=" << (unlock_items ? 1 : 0) << '\n';
                outfile << "unlock_levels=" << (unlock_levels ? 1 : 0) << '\n';
                outfile << "unlock_pro=" << (unlock_pro ? 1 : 0) << '\n';
                outfile << "unlock_bits=" << (unlock_bits ? 1 : 0) << '\n';
                outfile << "unlock_music=" << (unlock_music ? 1 : 0) << '\n';
                outfile << "unlock_custom=" << unlock_custom << '\n';
                outfile << "gumcount=" << gumcount << '\n';
                outfile << "itemcount=" << itemcount << '\n';
                outfile << "unlock_level=" << unlock_level << '\n';
                outfile << "unlock_upload=" << (unlock_upload ? 1 : 0) << '\n';
                outfile << "gumspin=" << gumspin << '\n';
                outfile << "gumspin_interval=" << gumspin_interval << '\n';
                outfile << "statsdump=" << (statsdump ? 1 : 0) << '\n';
                outfile << "statsmode=" << statsmode << '\n';
                outfile << "networkpassword=" << networkpassword << '\n';
            }
            outfile.close();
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
                if (sep == std::string::npos) // must have a value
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
                        playername = value.substr(0, sizeof(Protection::CustomName) - 1);
                    }
                    break;
                case FNV32("isfriendsonly"):
                    isfriendsonly = parse_flag(value) != 0;
                    break;
                case FNV32("autoinstallmods"):
                    autoinstallmods = parse_flag(value) == 1;
                    break;
                case FNV32("unlockall"):
                    unlockall = parse_flag(value) == 1;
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
                case FNV32("unlock_custom"):
                    unlock_custom = value;
                    break;
                case FNV32("gumcount"):
                    gumcount = parse_flag(value);
                    break;
                case FNV32("itemcount"):
                    itemcount = parse_flag(value);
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
                case FNV32("unlockallkey"):
                    unlockallkey = parse_vkey(value);
                    break;
                case FNV32("networkpassword"):
                    if (value.size() > MaxPasswordLength)
                    {
                        value.resize(MaxPasswordLength);
                    }
                    networkpassword = std::move(value);
                    break;
                default:
                    break;
                }
            }

            infile.close();
            update_watcher_time(path);
        }
    };

    patch_config user_config;
    HANDLE config_thread = nullptr;
    HANDLE config_thread_stop = nullptr;
    HANDLE hotkey_thread = nullptr;
    HANDLE hotkey_thread_stop = nullptr;
    // user_config is touched by the config watcher and by the hotkey watcher
    // (which rewrites the file when the toggle flips), so every read, write and
    // save of it is serialised.
    std::mutex config_mutex;

    void apply_settings()
    {
        SetPlayerName(user_config.playername.c_str());
        SetFriendsOnly(user_config.isfriendsonly);
        SetAutoInstallMods(user_config.autoinstallmods);
        SetUnlockAll(user_config.unlockall);
        SetUnlockAllKey(user_config.unlockallkey);
        SetSpoofCounts(user_config.gumcount, user_config.itemcount);

        // A non-zero count starts a run; the patch stops by itself when a
        // spend is refused.
        if (user_config.gumspin > 0)
        {
            loot_spin::RequestSpins(user_config.gumspin, user_config.gumspin_interval);
        }

        // Which session mode's stats tree the stats writer and dump work on.
        stats_ddl::Tree statsTree = stats_ddl::Tree::Auto;
        stats_ddl::ParseTree(user_config.statsmode, statsTree);
        stats_ddl::TargetTree().store(statsTree);

#if T7_STATS_DUMP_ENABLED
        if (user_config.statsdump)
        {
            stats_editor::Request(stats_editor::Mode::Full);
        }
#endif

        stats_unlock::Selection selection;
        selection.items = user_config.unlock_items;
        selection.levels = user_config.unlock_levels;
        selection.pro = user_config.unlock_pro;
        selection.bits = user_config.unlock_bits;
        selection.music = user_config.unlock_music;
        selection.custom = user_config.unlock_custom;
        selection.weaponLevel = user_config.unlock_level;
        selection.upload = user_config.unlock_upload;
        stats_unlock::SetSelection(selection);

        // Queued here, performed on a game thread: see stats_unlock.
        // Switching unlock profile on always writes; while it stays on, an edit
        // that leaves the stats request unchanged does not repeat the write.
        static bool wasUnlockProfileOn = false;
        if (user_config.unlockprofile)
        {
            stats_unlock::Request(!wasUnlockProfileOn);
        }
        wasUnlockProfileOn = user_config.unlockprofile;
        SetNetworkPassword(user_config.networkpassword.c_str());
    }

    DWORD WINAPI MainThread(LPVOID)
    {
        std::srand(static_cast<unsigned>(time(nullptr)));
        *(__int32*)OFFSET(0x11250898) = std::rand();

        // Wake once a second to keep the Arxan bypass alive and pick up config
        // edits, until Unload() signals the stop event.
        while (WaitForSingleObject(config_thread_stop, 1000) == WAIT_TIMEOUT)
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

    // True while the game's own window has keyboard focus, so the hotkey does
    // not fire while the player is typing in another application.
    bool game_window_has_focus()
    {
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(GetForegroundWindow(), &pid))
        {
            return false;
        }
        return pid == GetCurrentProcessId();
    }

    void toggle_unlock_all()
    {
        const std::lock_guard<std::mutex> lock(config_mutex);

        user_config.unlockall = !user_config.unlockall;
        SetUnlockAll(user_config.unlockall);

        // Remember the choice across restarts, but only when this install owns
        // t7patch.conf; with an injector the launcher pushes settings in and
        // would overwrite whatever we wrote.
        if (Protection::IsInjectorlessInstall)
        {
            user_config.saveto(PATCH_CONFIG_LOCATION);
        }

        OutputDebugStringA(user_config.unlockall
            ? "T7 Patch: unlock all enabled.\n"
            : "T7 Patch: unlock all disabled.\n");
    }

    DWORD WINAPI HotkeyThread(LPVOID)
    {
        bool was_down = false;

        // 50 ms is short enough that a normal keypress is never missed and the
        // thread still sleeps ~99% of the time.
        while (WaitForSingleObject(hotkey_thread_stop, 50) == WAIT_TIMEOUT)
        {
            const int key = Protection::UnlockAllKey;
            if (key <= 0)
            {
                was_down = false;
                continue;
            }

            const bool is_down = (GetAsyncKeyState(key) & 0x8000) != 0;
            if (is_down && !was_down && game_window_has_focus())
            {
                toggle_unlock_all();
            }
            was_down = is_down;
        }

        return 0;
    }

    void start_hotkey_thread()
    {
        if (hotkey_thread)
        {
            return;
        }

        hotkey_thread_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        hotkey_thread = CreateThread(nullptr, 0, HotkeyThread, nullptr, 0, nullptr);
    }

    void stop_hotkey_thread()
    {
        if (!hotkey_thread)
        {
            return;
        }

        SetEvent(hotkey_thread_stop);
        WaitForSingleObject(hotkey_thread, 5000);
        CloseHandle(hotkey_thread);
        CloseHandle(hotkey_thread_stop);
        hotkey_thread = nullptr;
        hotkey_thread_stop = nullptr;
    }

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

    void start_config_thread()
    {
        if (config_thread)
        {
            return;
        }

        config_thread_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        config_thread = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);
    }

    void stop_config_thread()
    {
        if (!config_thread)
        {
            return;
        }

        SetEvent(config_thread_stop);
        WaitForSingleObject(config_thread, 5000);
        CloseHandle(config_thread);
        CloseHandle(config_thread_stop);
        config_thread = nullptr;
        config_thread_stop = nullptr;
    }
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

void Protection::install()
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
    T7_BIND(ProbeLobbyInfo);
    T7_BIND(dwInstantHandleLobbyMessage);
    T7_BIND(NET_OutOfBandPrint);
    T7_BIND(dwCommonAddrToNetadr);
    T7_BIND(dwRegisterSecIDAndKey);
    T7_BIND(LobbyMsgRW_PrepWriteMsg);
    T7_BIND(LobbyMsgRW_PackageUShort);
    T7_BIND(LobbyMsgRW_PackageFloat);
    T7_BIND(MSG_Init);
    T7_BIND(MSG_WriteString);
    T7_BIND(MSG_WriteShort);
    T7_BIND(MSG_WriteByte);
    T7_BIND(MSG_WriteData);
    T7_BIND(Com_ControllerIndex_GetLocalClientNum);
    T7_BIND(Com_LocalClient_GetNetworkID);
    T7_BIND(NET_OutOfBandData);
    T7_BIND(LobbyMsgTransport_SendToAdr);
    T7_BIND(MSG_ReadData);
    T7_BIND(LobbyMsgRW_PrepReadData);
    T7_BIND(MSG_InfoResponse);
    T7_BIND(LobbyMsgRW_PackageChar);
    T7_BIND(I_stricmp);
    T7_BIND(dwInstantSendMessage);
    T7_BIND(LobbySession_GetControllingLobbySession);
    T7_BIND(LobbySession_GetSession);
    T7_BIND(LobbySession_GetClientByClientNum);
    T7_BIND(LobbySession_GetClientNetAdrByIndex);
    T7_BIND(LobbyJoin_Reserve);
    T7_BIND(CL_GetConfigString);
    T7_BIND(Cbuf_AddText);
#undef T7_BIND

    CachedXUID = **(__int64**)s_playerData_ptr;

    SetNetworkPassword(0);

    if (*CustomName)
    {
        memcpy((void*)REBASE(0x15E84638), CustomName, strlen(CustomName) + 1);
        memcpy((void*)PTR_Name1, CustomName, strlen(CustomName) + 1);
        memcpy((void*)PTR_Name2, CustomName, strlen(CustomName) + 1);
        if (!IsBadReadPtr((VOID*)s_playerData_ptr) && *(INT64*)s_playerData_ptr)
        {
            memset((void*)(*(INT64*)s_playerData_ptr + 0x8), 0, 16);
            memcpy((void*)(*(INT64*)s_playerData_ptr + 0x8), CustomName, strlen(CustomName) + 1);
        }
    }

    IHOOK_INSTALL(IsProcessorFeaturePresent, GetModuleHandleA(nullptr));
    old_IsProcessorFeaturePresent = oIsProcessorFeaturePresent
        ? reinterpret_cast<__int64>(oIsProcessorFeaturePresent)
        : reinterpret_cast<__int64>(&IsProcessorFeaturePresent);

    for (const auto& hook : SteamHooks())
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

    //Dvar_SetFromStringByName("sv_mapswitch", "0", true); // Caused inf black screen when loading campaign maps.

    Dvar_SetFromStringByName("maxvoicepacketsperframe", "0", true);

    if (IsInjectorlessInstall)
    {
        load_settings_initial();
        start_config_thread();
    }

    // Runs either way: with an injector the key still toggles the flag for this
    // session, it just is not written back to t7patch.conf.
    start_hotkey_thread();
}

void Protection::stop_background_tasks()
{
    stop_hotkey_thread();
    stop_config_thread();
}

void Protection::uninstall()
{
    stop_hotkey_thread();
    stop_config_thread();
    *(__int64*)PTR_lobbymsgprints = Protection::Old_lobbymsgprints;
    SetNetworkPassword(0);
    if (old_IsProcessorFeaturePresent)
    {
        Iat_hook_::detour_iat_ptr("IsProcessorFeaturePresent", (void*)old_IsProcessorFeaturePresent);
    }

    for (const auto& hook : SteamHooks())
    {
        SwapSteamAPIPointer(hook.library, hook.vtableIndex,
            reinterpret_cast<void*>(GetOriginalSteamPtr(hook.library, hook.vtableIndex)));
    }

    *(__int64*)PTR_UpdatePreloadIdleFN = REBASE(0x131E350);
}

char Protection::requestOut[0x20000]{};
char Protection::lobbyMsgCpy[0x50]{};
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
                inspector(lobbyMsgTypePtr, lobbyMsg);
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
        // bad packet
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
                return 4; // bad packet
            }

            bool expected = (i + 1) < *(__int32*)(_this + 24);
            bool result = LobbyMsgRW_PackageElement(lobbyMsg, expected);
            if (result && !expected)
            {
                return 5; // BoF attempt via package element overflow
            }
        }
    }

    return 0; // packet is fine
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
        // bad packet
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
            return 100 + 1; // bad packet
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
        // bad packet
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
        // bad packet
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

    __int32 lobbyMode = _this[5];

    if (!lobbyMode)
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
                // bad pack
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
            // bad packet
            return 5;
        }

        goto PackageOK;
    }

    lobbyMode--;
    if (!lobbyMode)
    {
        packageOK = packageOK && LobbyMsgRW_PackageInt(lobbyMsg, STR(votecount), (__int32*)(_this + 5397));
        LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(votes));

        int numVotes = *(__int32*)(_this + 5397);
        if (packageOK && (numVotes > 216))
        {
            // crash attempt via votecount BoF
            return 20 + 6;
        }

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
                return 6; // bad packet
            }

            index++;
            hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < numVotes));
        }

        if (hasNextElement)
        {
            // PERO
            return 20 + 3;
        }

        LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(clientlist));
        index = 0;
        hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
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
                // bad packet
                return 7;
            }

            index++;
            hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
        }

        if (hasNextElement)
        {
            // PERO
            return 20 + 4;
        }

        packageOK = packageOK && LobbyMsgRW_PackageInt(lobbyMsg, STR(settingssize), (__int32*)(_this + 7350));

        if ((_this[7350] <= 0) || (_this[7350] > 0xC000))
        {
            // BoF attempt
            return 20 + 5;
        }

        goto PackageOK;
    }

    lobbyMode--;
    if (!lobbyMode)
    {
        goto PackageOK;
    }

    if (lobbyMode == 1)
    {
        packageOK = packageOK
            && LobbyMsgRW_PackageInt(lobbyMsg, STR(compstate), _this + 5396)
            && LobbyMsgRW_PackageInt(lobbyMsg, STR(votecount), _this + 5397);

        if (!packageOK)
        {
            // bad packet
            return 10;
        }


        __int32 numVotes = _this[5397];
        if (_this[5397] > 216)
        {
            return 20 + 7;
        }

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
                return 8; // bad packet
            }

            index++;
            hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < numVotes));
        }

        if (hasNextElement)
        {
            // PERO
            return 20 + 8;
        }

        LobbyMsgRW_PackageArrayStart(lobbyMsg, STR(clientlist));
        index = 0;
        hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));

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
                // bad packet
                return 9;
            }

            index++;
            hasNextElement = LobbyMsgRW_PackageElement(lobbyMsg, (index < 18));
        }

        if (hasNextElement)
        {
            // PERO
            return 20 + 9;
        }

        goto PackageOK;
    }

PackageOK:

    return 0;
}

bool Protection::CheckPendingInfoRequests(__int64 XUID, msg_t* _msg)
{
    msg_t cpyMsg;
    memcpy(&cpyMsg, _msg, sizeof(msg_t));

    unsigned int size = cpyMsg.cursize - cpyMsg.readcount;
    if (size < 2048u)
    {
        char data[2048]{};
        MSG_ReadData(&cpyMsg, data, size);

        if (!cpyMsg.overflowed)
        {
            LobbyMsg lobby_msg{};
            if (!LobbyMsgRW_PrepReadData(&lobby_msg, data, size))
            {
                return false; // not a lobby message; let the game handle it
            }

            if (lobby_msg.msgType == MESSAGE_TYPE_INFO_RESPONSE)
            {
                Msg_InfoResponse response{};
                __int32 result = MSG_InfoResponseSafe(&response, &lobby_msg);
                if (result)
                {
                    return true;
                }

                dwInstantHandleLobbyMessage(XUID, 0, (char*)_msg);
                return true;
            }
            else
            {
                if (!XUID || XUID == **(__int64**)s_playerData_ptr)
                {
                    return false; // local sender
                }

                INT64 expectedMask = 0x110000000000000;
                INT64 andMask = 0xFFFF00000000000;

                if (Protection::IsFriendsOnly)
                {
                    if ((andMask & XUID) != expectedMask)
                    {
                        return false; // server or splitscreen
                    }

                    if (IsFriendByXUIDUncached(XUID))
                    {
                        return false; // they are a friend! lets respond
                    }

                    // not a friend, dont respond
                    return true;
                }
            }
        }
    }

    return false;
}

int Protection::MSG_InfoResponseSafe(Msg_InfoResponse* infoResponse, LobbyMsg* lm)
{
    bool packIsOK = true;
    packIsOK = LobbyMsgRW_PackageUInt(lm, "nonce", (unsigned __int32*)&infoResponse->nonce)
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
