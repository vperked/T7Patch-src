#include "update.h"
#include "inject.h"
#include "util.h"

#include <winhttp.h>
#include <bcrypt.h>

#include <cctype>
#include <cstring>
#include <cwctype>
#include <iterator>
#include <memory>
#include <vector>

namespace update
{
	namespace
	{
		constexpr const wchar_t* kApiHost = L"api.github.com";
		constexpr const wchar_t* kLatestReleasePath =
			L"/repos/vperked/T7Patch-src/releases/latest";

		// What a worker thread needs to report back.
		struct Job
		{
			HWND window;
			UINT doneMessage;
			std::wstring currentVersion;
		};

		void startThread(LPTHREAD_START_ROUTINE routine, Job* job)
		{
			if (const HANDLE thread = CreateThread(nullptr, 0, routine, job, 0, nullptr))
			{
				CloseHandle(thread);
			}
			else
			{
				delete job;
			}
		}

		// Hands `result` to the window, which deletes it; nobody else will if
		// the window is already gone.
		template <typename Result>
		void post(const Job& job, Result* result)
		{
			if (!PostMessageW(job.window, job.doneMessage, 0, reinterpret_cast<LPARAM>(result)))
			{
				delete result;
			}
		}

		class InternetHandle
		{
		public:
			explicit InternetHandle(HINTERNET handle) : handle_(handle) {}
			~InternetHandle()
			{
				if (handle_)
				{
					WinHttpCloseHandle(handle_);
				}
			}
			InternetHandle(const InternetHandle&) = delete;
			InternetHandle& operator=(const InternetHandle&) = delete;

			HINTERNET get() const { return handle_; }
			explicit operator bool() const { return handle_ != nullptr; }

		private:
			HINTERNET handle_;
		};

		// A generic agent: GitHub rejects requests without one, and nothing
		// about the person using this belongs in it.
		HINTERNET openSession(int connectMs, int transferMs)
		{
			const HINTERNET session = WinHttpOpen(L"T7Patch-Updater",
				WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
				WINHTTP_NO_PROXY_BYPASS, 0);
			if (session)
			{
				WinHttpSetTimeouts(session, connectMs, connectMs, transferMs, transferMs);
			}
			return session;
		}

		HINTERNET openGet(HINTERNET connection, const wchar_t* path)
		{
			return WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
				WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
		}

		// The response's HTTP status, 0 when it cannot be read.
		unsigned statusOf(HINTERNET request)
		{
			DWORD code = 0;
			DWORD size = sizeof(code);
			WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
			return code;
		}

		// One HTTPS GET. Returns the body, or empty with `status` left at what
		// the server said (0 when the request never got that far).
		std::string httpGet(const wchar_t* host, const wchar_t* path, unsigned& status)
		{
			std::string body;
			status = 0;

			const InternetHandle session(openSession(4000, 6000));
			if (!session)
			{
				return body;
			}
			const InternetHandle connection(WinHttpConnect(session.get(), host,
				INTERNET_DEFAULT_HTTPS_PORT, 0));
			if (!connection)
			{
				return body;
			}
			const InternetHandle request(openGet(connection.get(), path));
			if (!request)
			{
				return body;
			}

			const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
			if (!WinHttpSendRequest(request.get(), headers, static_cast<DWORD>(-1),
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
				!WinHttpReceiveResponse(request.get(), nullptr))
			{
				return body;
			}
			status = statusOf(request.get());

			for (;;)
			{
				DWORD available = 0;
				if (!WinHttpQueryDataAvailable(request.get(), &available) || available == 0)
				{
					break;
				}
				if (body.size() + available > 512 * 1024)
				{
					break;   // a release blob should never be this big
				}
				std::string chunk(available, '\0');
				DWORD read = 0;
				if (!WinHttpReadData(request.get(), chunk.data(), available, &read) || read == 0)
				{
					break;
				}
				body.append(chunk.data(), read);
			}
			return body;
		}

		// Pulls one "key":"value" out of a JSON object. Enough for two string
		// fields; a parser would be a library this build does not have.
		std::string jsonField(const std::string& json, const char* key)
		{
			const std::string needle = std::string("\"") + key + "\"";
			std::size_t at = json.find(needle);
			if (at == std::string::npos)
			{
				return {};
			}
			at = json.find(':', at + needle.size());
			if (at == std::string::npos)
			{
				return {};
			}
			++at;
			while (at < json.size() && (json[at] == ' ' || json[at] == '\t'))
			{
				++at;
			}
			if (at >= json.size() || json[at] != '"')
			{
				return {};
			}
			++at;
			std::string value;
			while (at < json.size() && json[at] != '"')
			{
				if (json[at] == '\\' && at + 1 < json.size())
				{
					++at;   // keep it simple: take the escaped char as-is
				}
				value += json[at];
				++at;
			}
			return value;
		}

		struct Version
		{
			int major = 0;
			int minor = 0;

			bool valid() const { return major > 0 || minor > 0; }
			bool newerThan(const Version& other) const
			{
				return major != other.major ? major > other.major : minor > other.minor;
			}
		};

		// First "<digits>.<digits>" in the text, so it reads both "Version 3.10"
		// and a "v3.11" release tag.
		Version parseVersion(const std::wstring& text)
		{
			const auto readNumber = [&](std::size_t& at)
			{
				int value = 0;
				while (at < text.size() && iswdigit(text[at]))
				{
					value = value * 10 + (text[at] - L'0');
					++at;
				}
				return value;
			};

			for (std::size_t i = 0; i < text.size(); ++i)
			{
				if (!iswdigit(text[i]))
				{
					continue;
				}
				std::size_t cut = i;
				const int major = readNumber(cut);
				if (cut >= text.size() || text[cut] != L'.')
				{
					i = cut;
					continue;
				}
				++cut;
				if (cut >= text.size() || !iswdigit(text[cut]))
				{
					i = cut;
					continue;
				}
				const int minor = readNumber(cut);
				return Version{ major, minor };
			}
			return {};
		}

		DWORD WINAPI checkThread(LPVOID parameter)
		{
			const std::unique_ptr<Job> job(static_cast<Job*>(parameter));
			const util::Stopwatch watch;
			auto* result = new CheckResult();

			unsigned status = 0;
			const std::string body = httpGet(kApiHost, kLatestReleasePath, status);
			result->status = status;
			result->reached = status != 0;
			result->ms = watch.ms();

			if (status == 200)
			{
				const std::wstring tag = util::widen(jsonField(body, "tag_name"));
				const std::string page = jsonField(body, "html_url");
				result->latest = tag;
				result->url = page.empty() ? kReleasesPage : util::widen(page);

				const Version latest = parseVersion(tag);
				const Version mine = parseVersion(job->currentVersion);
				result->available = latest.valid() && mine.valid() && latest.newerThan(mine);
			}

			post(*job, result);
			return 0;
		}

		// Installing an update
		//
		// Only reached when "Install updates automatically" is on and the
		// check found a newer release. It downloads the two loose binaries
		// the release publishes (no zip: this build has no unzip of its own)
		// and swaps them in beside the running exe.
		//
		// Windows will not let a running image or a loaded DLL be
		// overwritten, but it will let it be RENAMED. So each file is moved
		// aside to .old and the new one takes its place; the running copy
		// keeps executing from the renamed file and the next start picks up
		// the new one. Leftover .old files are swept at startup.
		//
		// The patch DLL is skipped while the game holds it - renaming it
		// under a running game would leave the game on the old code with no
		// way back.

		// The folder this executable runs from, "." when it cannot be told.
		std::wstring exeFolder()
		{
			const std::wstring folder = util::parentOf(util::exePath());
			return folder.empty() ? std::wstring(L".") : folder;
		}

		std::size_t skipSpace(const std::string& json, std::size_t at)
		{
			while (at < json.size() &&
				(json[at] == ' ' || json[at] == '\t' || json[at] == '\r' || json[at] == '\n'))
			{
				++at;
			}
			return at;
		}

		// Finds `"key"` followed by a colon, with any spacing around it, at or
		// after `from`. Returns the position just past the colon.
		std::size_t findKey(const std::string& json, const std::string& key, std::size_t from)
		{
			const std::string quoted = "\"" + key + "\"";
			for (std::size_t at = json.find(quoted, from); at != std::string::npos;
				at = json.find(quoted, at + 1))
			{
				const std::size_t colon = skipSpace(json, at + quoted.size());
				if (colon < json.size() && json[colon] == ':')
				{
					return colon + 1;
				}
			}
			return std::string::npos;
		}

		// The string value starting at `at` (after skipping spaces), or empty.
		// Release names and URLs have no escapes worth decoding.
		std::string stringAt(const std::string& json, std::size_t at)
		{
			at = skipSpace(json, at);
			if (at >= json.size() || json[at] != '"')
			{
				return {};
			}
			const std::size_t close = json.find('"', at + 1);
			return close == std::string::npos ? std::string() : json.substr(at + 1, close - at - 1);
		}

		// One asset in a GitHub release payload: its download URL and, when
		// GitHub reports one, its SHA-256 (the asset's "digest").
		struct Asset
		{
			std::string url;
			std::string sha256;   // lowercase hex, or empty
		};

		// The asset objects sit in "assets": [...], each one a flat object
		// apart from "uploader". Its fields are read up to the next asset's
		// "browser_download_url" boundary, so a field from the next asset is
		// never taken for this one. Spacing is not assumed: the API sends
		// compact JSON only for some Accept headers.
		Asset findAsset(const std::string& json, const char* assetName)
		{
			Asset asset;
			for (std::size_t at = findKey(json, "name", 0); at != std::string::npos;
				at = findKey(json, "name", at))
			{
				if (stringAt(json, at) != assetName)
				{
					continue;
				}
				const std::size_t urlAt = findKey(json, "browser_download_url", at);
				if (urlAt == std::string::npos)
				{
					return {};
				}
				asset.url = stringAt(json, urlAt);
				// "digest" comes before the URL in GitHub's payload; look for it
				// between the name and the URL, falling back to just after it.
				std::size_t digestAt = findKey(json, "digest", at);
				const std::size_t nextAsset = findKey(json, "browser_download_url", urlAt);
				if (digestAt != std::string::npos &&
					(nextAsset == std::string::npos || digestAt < nextAsset))
				{
					const std::string digest = stringAt(json, digestAt);
					if (digest.rfind("sha256:", 0) == 0)
					{
						asset.sha256 = digest.substr(7);
						for (char& c : asset.sha256)
						{
							c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
						}
					}
				}
				return asset;
			}
			return asset;
		}

		// SHA-256 of a file as lowercase hex, empty on any failure.
		std::string sha256Of(const std::wstring& path)
		{
			const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				return {};
			}
			BCRYPT_ALG_HANDLE algorithm = nullptr;
			BCRYPT_HASH_HANDLE hash = nullptr;
			unsigned char digest[32]{};
			bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm,
					BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
				BCRYPT_SUCCESS(BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0));
			std::vector<unsigned char> chunk(64 * 1024);
			while (ok)
			{
				DWORD read = 0;
				if (!ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr))
				{
					ok = false;
					break;
				}
				if (read == 0)
				{
					break;
				}
				ok = BCRYPT_SUCCESS(BCryptHashData(hash, chunk.data(), read, 0));
			}
			ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0));
			if (hash)
			{
				BCryptDestroyHash(hash);
			}
			if (algorithm)
			{
				BCryptCloseAlgorithmProvider(algorithm, 0);
			}
			CloseHandle(file);
			if (!ok)
			{
				return {};
			}
			static const char hex[] = "0123456789abcdef";
			std::string out;
			for (const unsigned char byte : digest)
			{
				out += hex[byte >> 4];
				out += hex[byte & 15];
			}
			return out;
		}

		// Release assets are served from github.com and, after GitHub's
		// redirect, from *.githubusercontent.com. Anything else is not a
		// release of ours.
		bool isReleaseHost(const std::wstring& host)
		{
			const auto endsWith = [&](const wchar_t* suffix)
			{
				const std::size_t length = wcslen(suffix);
				return host.size() >= length &&
					_wcsicmp(host.c_str() + host.size() - length, suffix) == 0;
			};
			return _wcsicmp(host.c_str(), L"github.com") == 0 ||
				endsWith(L".githubusercontent.com");
		}

		// True for an https:// URL on a release host.
		bool isReleaseUrl(const wchar_t* url)
		{
			URL_COMPONENTS parts{};
			parts.dwStructSize = sizeof(parts);
			wchar_t host[256]{};
			parts.lpszHostName = host;
			parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
			return WinHttpCrackUrl(url, 0, 0, &parts) &&
				parts.nScheme == INTERNET_SCHEME_HTTPS && isReleaseHost(host);
		}

		// A staged binary has to be what it claims before it replaces a
		// working one: a 64-bit PE of the right kind, and for the patch DLL
		// one that exports the entry point the injector calls. A truncated or
		// HTML-error download fails here instead of becoming the new exe or
		// DLL.
		bool isValidStagedBinary(const std::wstring& path, bool expectDll)
		{
			constexpr DWORD kMaxBinaryBytes = 64u * 1024u * 1024u;
			const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				return false;
			}
			const DWORD length = GetFileSize(file, nullptr);
			if (length == INVALID_FILE_SIZE || length < 0x400 || length > kMaxBinaryBytes)
			{
				CloseHandle(file);
				return false;
			}
			std::string bytes(length, '\0');
			DWORD read = 0;
			const bool readAll = ReadFile(file, bytes.data(), length, &read, nullptr) && read == length;
			CloseHandle(file);
			if (!readAll)
			{
				return false;
			}

			IMAGE_DOS_HEADER dos{};
			std::memcpy(&dos, bytes.data(), sizeof(dos));
			if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
				static_cast<std::size_t>(dos.e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > bytes.size())
			{
				return false;
			}
			IMAGE_NT_HEADERS64 nt{};
			std::memcpy(&nt, bytes.data() + dos.e_lfanew, sizeof(nt));
			if (nt.Signature != IMAGE_NT_SIGNATURE ||
				nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
				nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
				((nt.FileHeader.Characteristics & IMAGE_FILE_DLL) != 0) != expectDll)
			{
				return false;
			}
			return !expectDll || bytes.find("zbr_run_gamemode_lui") != std::string::npos;
		}

		// Streams a response body into `file`. Success is earned: only a clean
		// end of stream with every announced byte written counts; a dropped
		// connection or a failed read or write does not.
		bool saveBody(HINTERNET request, HANDLE file)
		{
			// What the server says the body is; absent means unknown.
			DWORD announced = 0;
			DWORD announcedSize = sizeof(announced);
			const bool knowsLength = WinHttpQueryHeaders(request,
				WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX, &announced, &announcedSize,
				WINHTTP_NO_HEADER_INDEX) != FALSE;

			std::vector<char> chunk(64 * 1024);
			unsigned long long total = 0;
			for (;;)
			{
				DWORD available = 0;
				if (!WinHttpQueryDataAvailable(request, &available))
				{
					return false;
				}
				if (available == 0)
				{
					break;   // clean end of stream
				}
				const DWORD want = available > chunk.size()
					? static_cast<DWORD>(chunk.size()) : available;
				DWORD read = 0;
				DWORD written = 0;
				if (!WinHttpReadData(request, chunk.data(), want, &read) || read == 0 ||
					!WriteFile(file, chunk.data(), read, &written, nullptr) || written != read)
				{
					return false;
				}
				total += read;
			}
			return total > 0 && (!knowsLength || total == announced);
		}

		// GETs a URL to a file. Follows the redirect GitHub uses for assets,
		// so the host is taken from the URL rather than assumed - and checked
		// again where the redirect landed. Never over plain http.
		bool downloadTo(const std::wstring& url, const std::wstring& target)
		{
			URL_COMPONENTS parts{};
			parts.dwStructSize = sizeof(parts);
			wchar_t host[256]{};
			wchar_t path[2048]{};
			parts.lpszHostName = host;
			parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
			parts.lpszUrlPath = path;
			parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
			if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) ||
				parts.nScheme != INTERNET_SCHEME_HTTPS || !isReleaseHost(host))
			{
				return false;
			}

			const InternetHandle session(openSession(5000, 20000));
			if (!session)
			{
				return false;
			}
			const InternetHandle connection(WinHttpConnect(session.get(), host, parts.nPort, 0));
			if (!connection)
			{
				return false;
			}
			const InternetHandle request(openGet(connection.get(), path));
			if (!request)
			{
				return false;
			}
			if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
				!WinHttpReceiveResponse(request.get(), nullptr))
			{
				return false;
			}
			if (statusOf(request.get()) != 200)
			{
				return false;
			}

			// After the redirect: the file must still come from GitHub.
			wchar_t finalUrl[2048]{};
			DWORD finalUrlBytes = sizeof(finalUrl);
			if (!WinHttpQueryOption(request.get(), WINHTTP_OPTION_URL, finalUrl, &finalUrlBytes) ||
				!isReleaseUrl(finalUrl))
			{
				return false;
			}

			const HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0,
				nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				return false;
			}
			const bool ok = saveBody(request.get(), file);
			CloseHandle(file);
			if (!ok)
			{
				DeleteFileW(target.c_str());
			}
			return ok;
		}

		// Moves `staged` over `live`, parking whatever is there as .old.
		bool swapInPlace(const std::wstring& live, const std::wstring& staged)
		{
			const std::wstring parked = live + L".old";
			DeleteFileW(parked.c_str());
			if (GetFileAttributesW(live.c_str()) != INVALID_FILE_ATTRIBUTES &&
				!MoveFileExW(live.c_str(), parked.c_str(), MOVEFILE_REPLACE_EXISTING))
			{
				return false;   // in use and not even renameable
			}
			if (!MoveFileExW(staged.c_str(), live.c_str(), MOVEFILE_REPLACE_EXISTING))
			{
				MoveFileExW(parked.c_str(), live.c_str(), MOVEFILE_REPLACE_EXISTING);
				return false;
			}
			return true;
		}

		// Fetches, checks and swaps in the newest release. Returns why it did
		// not, or empty once both files are in place.
		std::wstring installLatest()
		{
			unsigned status = 0;
			const std::string body = httpGet(kApiHost, kLatestReleasePath, status);
			if (status != 200)
			{
				return L"could not read the release";
			}

			const Asset exe = findAsset(body, "T7PatchSettings.exe");
			const Asset dll = findAsset(body, "T7Patch.dll");
			const std::string& exeUrl = exe.url;
			const std::string& dllUrl = dll.url;
			if (exeUrl.empty() || dllUrl.empty())
			{
				return L"that release has no loose binaries to install";
			}

			const std::wstring here = exeFolder();
			const std::wstring stagedExe = here + L"\\T7PatchSettings.exe.new";
			const std::wstring stagedDll = here + L"\\T7Patch.dll.new";
			const auto discardStaged = [&]
			{
				DeleteFileW(stagedExe.c_str());
				DeleteFileW(stagedDll.c_str());
			};

			const bool gotExe = downloadTo(util::widen(exeUrl), stagedExe);
			const bool gotDll = downloadTo(util::widen(dllUrl), stagedDll);
			if (!gotExe || !gotDll)
			{
				discardStaged();
				return L"the download did not finish";
			}
			// GitHub records a SHA-256 for every asset uploaded since mid-2025;
			// when it has one, the bytes must match it exactly, so a truncated
			// or altered download cannot pass for the release. Older releases
			// have none, and fall back to the shape check alone.
			const auto matches = [](const Asset& asset, const std::wstring& staged)
			{
				return asset.sha256.empty() || sha256Of(staged) == asset.sha256;
			};
			if (!matches(exe, stagedExe) || !matches(dll, stagedDll))
			{
				discardStaged();
				return L"the download does not match the release's checksum";
			}
			if (!isValidStagedBinary(stagedExe, false) || !isValidStagedBinary(stagedDll, true))
			{
				discardStaged();
				return L"the download is not a valid T7 Patch binary";
			}

			// All or nothing: the exe and the DLL ship as a pair, so neither is
			// swapped unless both can be. The game holding the DLL means
			// leaving it on the old code, and the exe with it, rather than
			// splitting the pair.
			if (inject::gameIsRunning())
			{
				discardStaged();
				return L"close Black Ops III first - the patch is in use";
			}

			// The DLL goes first because a failed exe swap can still be undone
			// by moving the parked DLL back.
			const std::wstring liveDll = here + L"\\T7Patch.dll";
			if (!swapInPlace(liveDll, stagedDll))
			{
				discardStaged();
				return L"could not replace the patch DLL";
			}
			if (!swapInPlace(util::exePath(), stagedExe))
			{
				// Put the old DLL back so the pair still matches.
				MoveFileExW((liveDll + L".old").c_str(), liveDll.c_str(), MOVEFILE_REPLACE_EXISTING);
				discardStaged();
				return L"could not replace the settings window";
			}
			return {};
		}

		DWORD WINAPI installThread(LPVOID parameter)
		{
			const std::unique_ptr<Job> job(static_cast<Job*>(parameter));
			const util::Stopwatch watch;
			auto* result = new InstallResult();
			result->problem = installLatest();
			result->ok = result->problem.empty();
			result->ms = watch.ms();
			post(*job, result);
			return 0;
		}
	}

	void startCheck(HWND window, UINT doneMessage, const wchar_t* currentVersion)
	{
		startThread(checkThread, new Job{ window, doneMessage, currentVersion });
	}

	void startInstall(HWND window, UINT doneMessage)
	{
		startThread(installThread, new Job{ window, doneMessage, {} });
	}

	void sweepOldFiles()
	{
		const std::wstring here = exeFolder();
		for (const wchar_t* name : { L"\\T7PatchSettings.exe.old", L"\\T7Patch.dll.old" })
		{
			DeleteFileW((here + name).c_str());
		}
	}
}
