#pragma once
// Parallel copy / move engine. Design ported from rustyfiles (MIT, github.com/gelenmedya/rustyfiles,
// crates/rf-win/src/fastcopy.rs): many files at once with CopyFile2 instead of the shell's
// one-file-at-a-time pipeline.
//
// * Moves on one volume are renames. Onto another volume they are copies, and each source file is
//   deleted only after its copy has the same size.
// * Folders merge. Clashing names are put to the caller once, for the whole transfer.
// * "Replace" copies to a temporary name and swaps it in, so a failed or cancelled copy never
//   costs the file that was there.
// * Big files start first; small files are taken from each destination folder in turn, so threads
//   do not queue on one folder's lock.
// * Threads per disk: 1 for a spinning disk, 2 for USB sticks, shares and unknown disks, up to 8
//   for a SATA SSD and up to 16 for NVMe.
// * Left to the shell (returned in Outcome): items containing links or junctions, a folder into
//   itself, and files that failed here (in use, access denied), so the shell can ask or elevate.
//
// Blocking: call from a worker thread.
#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#pragma comment(lib, "user32.lib")  // CharLowerBuffW

namespace fxp::fastcopy {
using std::wstring;
using std::vector;

enum class Resolve { Replace, KeepBoth, Skip, Cancel };

struct Progress {
    std::atomic<bool> cancel{false};
    std::atomic<uint64_t> total{0}, done{0};
};

struct Outcome {
    vector<wstring> whole;                        // top-level sources for the shell
    vector<std::pair<wstring, wstring>> failed;  // (file, destination folder) for the shell
    size_t files = 0;                             // files copied or moved here
    bool cancelled = false;
};

// Called once when names clash: how many, and the first clashing name.
using AskFn = std::function<Resolve(size_t count, const wstring& first)>;

namespace detail {
constexpr uint64_t BIG = 8ull << 20;            // started first
constexpr uint64_t RENAME_WEIGHT = 64ull << 10;  // a rename counts as this many bytes
constexpr uint64_t HOLD_MIN = 1ull << 20;       // sources held open against deletion while copied

enum class Op { Copy, Rename };
struct Job { wstring src, dst; uint64_t size = 0; Op op = Op::Copy; bool replace = false; };
struct Info { DWORD attr = INVALID_FILE_ATTRIBUTES; uint64_t size = 0; };
struct Conflict { Job job; bool srcDir = false; };

inline wstring Join(const wstring& a, const wstring& b) { return (!a.empty() && a.back() == L'\\') ? a + b : a + L"\\" + b; }
inline wstring NameOf(const wstring& p) {
    size_t e = p.find_last_not_of(L'\\');
    if (e == wstring::npos) return L"";
    size_t s = p.find_last_of(L'\\', e);
    size_t b = (s == wstring::npos) ? 0 : s + 1;
    return p.substr(b, e - b + 1);
}
inline wstring ParentOf(const wstring& p) {
    size_t s = p.find_last_of(L'\\');
    if (s == wstring::npos) return L"";
    return (s == 2 && p[1] == L':') ? p.substr(0, 3) : p.substr(0, s);
}
// Paths over MAX_PATH need the \\?\ form.
inline wstring Long(const wstring& p) {
    if (p.rfind(L"\\\\?\\", 0) == 0) return p;
    if (p.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + p.substr(2);
    if (p.size() >= 2 && p[1] == L':') return L"\\\\?\\" + p;
    return p;
}
inline wstring Key(wstring p) {
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    if (!p.empty()) CharLowerBuffW(p.data(), (DWORD)p.size());
    return p;
}
inline bool Inside(const wstring& inner, const wstring& outer) {
    wstring i = Key(inner), o = Key(outer);
    if (i == o) return true;
    if (o.back() != L'\\') o += L'\\';
    return i.rfind(o, 0) == 0;
}
inline Info Stat(const wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(Long(p).c_str(), GetFileExInfoStandard, &d)) return {};
    return {d.dwFileAttributes, ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow};
}
inline bool Exists(const wstring& p) { return Stat(p).attr != INVALID_FILE_ATTRIBUTES; }
inline bool IsDir(const Info& i) { return i.attr != INVALID_FILE_ATTRIBUTES && (i.attr & FILE_ATTRIBUTE_DIRECTORY); }
inline bool IsReparse(const Info& i) { return i.attr != INVALID_FILE_ATTRIBUTES && (i.attr & FILE_ATTRIBUTE_REPARSE_POINT); }

inline bool FileId(const wstring& p, BY_HANDLE_FILE_INFORMATION& fi) {
    HANDLE h = CreateFileW(Long(p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = GetFileInformationByHandle(h, &fi) != FALSE;
    CloseHandle(h);
    return ok;
}
// The same file reached by two paths (a mapped drive and its share, a junction, subst).
inline bool SameFile(const wstring& a, const wstring& b) {
    BY_HANDLE_FILE_INFORMATION x{}, y{};
    return FileId(a, x) && FileId(b, y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}
inline bool SameVolume(const wstring& a, const wstring& b) {
    BY_HANDLE_FILE_INFORMATION x{}, y{};
    return FileId(a, x) && FileId(b, y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber;
}

template <class F> inline bool ForEach(const wstring& dir, F&& f) {  // f(name, Info); false = unreadable
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(Long(Join(dir, L"*")).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        f(wstring(fd.cFileName), Info{fd.dwFileAttributes, ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}
inline bool HasLink(const wstring& dir) {
    bool link = false;
    vector<wstring> stack{dir};
    while (!stack.empty() && !link) {
        wstring d = stack.back(); stack.pop_back();
        if (!ForEach(d, [&](const wstring& n, const Info& i) {
                if (IsReparse(i)) link = true;
                else if (IsDir(i)) stack.push_back(Join(d, n));
            })) return true;
    }
    return link;
}

struct Plan {
    vector<wstring> dirs;                                 // folders to create, parents first
    vector<std::tuple<wstring, wstring, DWORD>> newDirs;  // (source, copy, attributes) set at the end
    vector<wstring> srcDirs;                              // merged or moved source folders, removed when empty
    vector<Job> jobs;
    vector<Conflict> conflicts;
    vector<wstring> whole;
    std::set<wstring> taken;  // destination keys already planned

    // "name (2).ext", "name (3).ext", ...: the first that neither exists nor is planned.
    wstring FreeName(const wstring& dst, bool isDir) const {
        wstring dir = ParentOf(dst), name = NameOf(dst), stem = name, ext;
        size_t dot = name.rfind(L'.');
        if (!isDir && dot != wstring::npos && dot > 0) { stem = name.substr(0, dot); ext = name.substr(dot); }
        for (int n = 2;; ++n) {
            wstring p = Join(dir, stem + L" (" + std::to_wstring(n) + L")" + ext);
            if (!taken.count(Key(p)) && !Exists(p)) return p;
        }
    }

    bool NewTree(const wstring& src, const wstring& dst, const Info& si, bool move) {
        taken.insert(Key(dst));
        dirs.push_back(dst);
        newDirs.emplace_back(src, dst, si.attr);
        if (move) srcDirs.push_back(src);
        vector<std::pair<wstring, wstring>> stack{{src, dst}};
        bool ok = true;
        while (!stack.empty() && ok) {
            auto [from, to] = stack.back(); stack.pop_back();
            bool read = ForEach(from, [&](const wstring& n, const Info& i) {
                if (!ok) return;
                if (IsReparse(i)) { ok = false; return; }
                wstring a = Join(from, n), b = Join(to, n);
                if (IsDir(i)) {
                    dirs.push_back(b);
                    newDirs.emplace_back(a, b, i.attr);
                    if (move) srcDirs.push_back(a);
                    stack.emplace_back(a, b);
                } else jobs.push_back({a, b, i.size, Op::Copy});
            });
            ok = ok && read;
        }
        return ok;
    }

    // rename: a move on one volume. move: delete sources afterwards.
    bool Visit(const wstring& src, const wstring& dst, const Info& si, bool rename, bool move) {
        if (taken.count(Key(dst))) return Visit(src, FreeName(dst, IsDir(si)), si, rename, move);
        Info di = Stat(dst);
        bool there = di.attr != INVALID_FILE_ATTRIBUTES;
        if (there && Key(src) == Key(dst)) {  // a copy into its own folder: a duplicate beside it
            if (move) return true;
            return Visit(src, FreeName(dst, IsDir(si)), si, rename, move);
        }
        if (there && SameFile(src, dst)) return true;  // the same file by another path: nothing to do
        if (!there && rename) {
            taken.insert(Key(dst));
            jobs.push_back({src, dst, RENAME_WEIGHT, Op::Rename});
            return true;
        }
        if (!there && IsDir(si)) return NewTree(src, dst, si, move);
        if (!there) {
            taken.insert(Key(dst));
            jobs.push_back({src, dst, si.size, Op::Copy});
            return true;
        }
        if (IsDir(si) && IsDir(di) && !IsReparse(di)) {  // folder onto folder: merge item by item
            srcDirs.push_back(src);
            bool ok = true;
            bool read = ForEach(src, [&](const wstring& n, const Info& i) {
                if (!ok) return;
                if (IsReparse(i)) { ok = false; return; }
                ok = Visit(Join(src, n), Join(dst, n), i, rename, move);
            });
            return read && ok;
        }
        if (IsDir(si) && HasLink(src)) return false;  // found before anything is asked
        conflicts.push_back({{src, dst, rename ? RENAME_WEIGHT : si.size, rename ? Op::Rename : Op::Copy}, IsDir(si)});
        return true;
    }

    // One top-level source. A link anywhere inside it sends all of it to the shell.
    void Top(const wstring& src, const wstring& destDir, bool move) {
        wstring name = NameOf(src);
        Info si = Stat(src);
        bool intoItself = IsDir(si) && Inside(destDir, src);
        if (name.empty() || si.attr == INVALID_FILE_ATTRIBUTES || IsReparse(si) || intoItself) {
            whole.push_back(src);
            return;
        }
        bool rename = move && SameVolume(src, destDir);
        Plan sub;
        sub.taken = taken;
        if (sub.Visit(src, Join(destDir, name), si, rename, move)) {
            taken = std::move(sub.taken);
            auto add = [](auto& to, auto& from) { to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end())); };
            add(dirs, sub.dirs); add(newDirs, sub.newDirs); add(srcDirs, sub.srcDirs); add(jobs, sub.jobs); add(conflicts, sub.conflicts);
        } else whole.push_back(src);
    }

    void Apply(Resolve r, bool move) {
        auto list = std::move(conflicts);
        conflicts.clear();
        for (auto& c : list) {
            if (r == Resolve::Skip) continue;
            // a file over a folder (or the other way) can't be replaced: keep both instead
            Resolve rr = (r == Resolve::Replace && (c.srcDir || IsDir(Stat(c.job.dst)))) ? Resolve::KeepBoth : r;
            if (rr == Resolve::Replace) { c.job.replace = true; jobs.push_back(c.job); continue; }
            wstring dst = FreeName(c.job.dst, c.srcDir);
            if (c.job.op == Op::Rename || !c.srcDir) {
                taken.insert(Key(dst));
                c.job.dst = dst;
                jobs.push_back(c.job);
            } else NewTree(c.job.src, dst, Stat(c.job.src), move);
        }
    }
};

// Big files first (they set the pace), then small files taken from each destination folder in turn.
inline vector<Job> Order(vector<Job> jobs) {
    vector<Job> out;
    std::map<wstring, size_t> at;
    vector<std::deque<Job>> folders;
    for (auto& j : jobs) {
        if (j.size >= BIG) { out.push_back(std::move(j)); continue; }
        auto [it, fresh] = at.emplace(Key(ParentOf(j.dst)), folders.size());
        if (fresh) folders.emplace_back();
        folders[it->second].push_back(std::move(j));
    }
    std::stable_sort(out.begin(), out.end(), [](const Job& a, const Job& b) { return a.size > b.size; });
    for (bool any = true; any;) {
        any = false;
        for (auto& q : folders) if (!q.empty()) { out.push_back(std::move(q.front())); q.pop_front(); any = true; }
    }
    return out;
}

// How many files at once a volume takes.
inline int ThreadsForPath(const wstring& path, int cores) {
    wstring p = path.rfind(L"\\\\?\\", 0) == 0 ? path.substr(4) : path;
    if (p.size() < 2 || p[1] != L':') return 2;  // a share or something else we can't ask
    wchar_t root[] = {p[0], L':', L'\\', 0};
    UINT dt = GetDriveTypeW(root);
    if (dt == DRIVE_REMOTE) return 2;
    if (dt == DRIVE_CDROM) return 1;
    wchar_t dev[] = {L'\\', L'\\', L'.', L'\\', p[0], L':', 0};
    HANDLE h = CreateFileW(dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 2;
    DWORD got = 0;
    int seek = -1;  // -1 unknown
    STORAGE_PROPERTY_QUERY q{StorageDeviceSeekPenaltyProperty, PropertyStandardQuery};
    DEVICE_SEEK_PENALTY_DESCRIPTOR sp{};
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &sp, sizeof sp, &got, nullptr) && got >= sizeof sp)
        seek = sp.IncursSeekPenalty ? 1 : 0;
    q.PropertyId = StorageDeviceProperty;
    STORAGE_DEVICE_DESCRIPTOR dd{};
    bool haveDev = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &dd, sizeof dd, &got, nullptr) != FALSE;
    CloseHandle(h);
    if (seek == 1) return 1;
    if (haveDev && dd.RemovableMedia) return 2;
    if (haveDev && seek == -1 && dd.BusType == BusTypeUsb) return 1;  // a USB enclosure that doesn't say: likely spinning
    if (haveDev && dd.BusType == BusTypeNvme) return std::clamp(cores, 4, 16);
    if (seek == 0) return std::clamp(cores, 4, 8);
    return 2;
}
inline wstring VolumeKey(const wstring& path) {
    wstring p = path.rfind(L"\\\\?\\", 0) == 0 ? path.substr(4) : path;
    if (p.size() >= 2 && p[1] == L':') return Key(p.substr(0, 2));
    size_t a = p.find(L'\\', 2), b = (a == wstring::npos) ? a : p.find(L'\\', a + 1);
    return Key(p.substr(0, b));
}
inline int ThreadsFor(const vector<wstring>& sources, const wstring& dest) {
    int cores = (int)(std::max)(1u, std::thread::hardware_concurrency());
    int most = std::clamp(cores, 4, 16);
    std::set<wstring> seen;  // once per drive or share
    auto look = [&](const wstring& p) { if (seen.insert(VolumeKey(p)).second) most = (std::min)(most, ThreadsForPath(p, cores)); };
    look(dest);
    for (const auto& s : sources) look(s);
    return most;
}

struct FileCtx { Progress* pr; uint64_t sent = 0; };
inline COPYFILE2_MESSAGE_ACTION CALLBACK OnChunk(const COPYFILE2_MESSAGE* m, PVOID ctx) {
    auto* c = static_cast<FileCtx*>(ctx);
    if (m->Type == COPYFILE2_CALLBACK_CHUNK_FINISHED) {
        uint64_t total = m->Info.ChunkFinished.uliTotalBytesTransferred.QuadPart;
        c->pr->done += total - (std::min)(total, c->sent);
        c->sent = total;
    }
    return c->pr->cancel ? COPYFILE2_PROGRESS_CANCEL : COPYFILE2_PROGRESS_CONTINUE;
}
// Files of 256 MB and up skip the file cache: faster for them, and they don't push everything else out of memory.
inline constexpr uint64_t UNBUFFERED_MIN = 256ull << 20;
// Buffered like Explorer below UNBUFFERED_MIN. A big source is held open (read/write sharing, no delete sharing) so it
// can't be deleted halfway; small ones aren't, because the second handle doubles their time.
inline bool CopyOne(const wstring& src, const wstring& dst, uint64_t size, Progress& pr, BOOL* cancel) {
    HANDLE held = INVALID_HANDLE_VALUE;
    if (size >= HOLD_MIN)
        held = CreateFileW(Long(src).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    FileCtx ctx{&pr};
    DWORD flags = COPY_FILE_FAIL_IF_EXISTS | (size >= UNBUFFERED_MIN ? COPY_FILE_NO_BUFFERING : 0);
    COPYFILE2_EXTENDED_PARAMETERS ep{sizeof ep, flags, cancel, OnChunk, &ctx};
    HRESULT hr = CopyFile2(Long(src).c_str(), Long(dst).c_str(), &ep);
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    uint64_t want = (std::max<uint64_t>)(size, 1);  // an empty file reports no chunk
    pr.done += want - (std::min)(want, ctx.sent);
    return SUCCEEDED(hr);
}
// Moves from over to, clearing a read-only flag in the way when replacing.
inline bool MoveIntoPlace(const wstring& from, const wstring& to, bool replace) {
    DWORD fl = replace ? MOVEFILE_REPLACE_EXISTING : 0;
    if (MoveFileExW(Long(from).c_str(), Long(to).c_str(), fl)) return true;
    if (!replace) return false;
    DWORD a = GetFileAttributesW(Long(to).c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_READONLY)) return false;
    SetFileAttributesW(Long(to).c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    return MoveFileExW(Long(from).c_str(), Long(to).c_str(), fl) != FALSE;
}
inline bool RunJob(const Job& j, Progress& pr, BOOL* cancel) {
    if (j.op == Op::Rename) {
        bool ok = MoveIntoPlace(j.src, j.dst, j.replace);
        pr.done += j.size;
        return ok;
    }
    if (!j.replace) return CopyOne(j.src, j.dst, j.size, pr, cancel);
    wstring tmp = Join(ParentOf(j.dst), L"." + NameOf(j.dst) + L"." + std::to_wstring(GetCurrentProcessId()) + L".fxpart");
    DeleteFileW(Long(tmp).c_str());
    if (!CopyOne(j.src, tmp, j.size, pr, cancel)) { DeleteFileW(Long(tmp).c_str()); return false; }
    if (MoveIntoPlace(tmp, j.dst, true)) return true;
    DeleteFileW(Long(tmp).c_str());
    return false;
}
inline bool DeleteSource(const wstring& p) {
    if (DeleteFileW(Long(p).c_str())) return true;
    DWORD a = GetFileAttributesW(Long(p).c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_READONLY)) return false;
    SetFileAttributesW(Long(p).c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    return DeleteFileW(Long(p).c_str()) != FALSE;
}
}  // namespace detail

// Copies (or moves) sources into destDir. What it can't do is in Outcome.whole / Outcome.failed
// for the shell. ask is called once if names clash; without it both are kept.
inline Outcome Transfer(bool move, const vector<wstring>& sources, const wstring& destDir, Progress& pr,
                        const AskFn& ask = nullptr, int threads = 0) {
    using namespace detail;
    Outcome out;
    if (!IsDir(Stat(destDir))) { out.whole = sources; return out; }
    Plan p;
    for (const auto& s : sources) p.Top(s, destDir, move);
    if (!p.conflicts.empty()) {
        Resolve r = ask ? ask(p.conflicts.size(), NameOf(p.conflicts.front().job.dst)) : Resolve::KeepBoth;
        if (r == Resolve::Cancel) { out.cancelled = true; return out; }
        p.Apply(r, move);
    }
    vector<Job> jobs = Order(std::move(p.jobs));
    for (const auto& d : p.dirs) CreateDirectoryW(Long(d).c_str(), nullptr);
    uint64_t total = 0;
    for (const auto& j : jobs) total += (std::max<uint64_t>)(j.size, 1);
    pr.total += total;
    if (threads <= 0) threads = ThreadsFor(sources, destDir);
    threads = std::clamp(threads, 1, (std::max)(1, (int)jobs.size()));

    volatile LONG cancel = FALSE;  // CopyFile2 stops when this turns non-zero (and removes the partial file)
    std::atomic<size_t> next{0};
    vector<char> ok(jobs.size(), 0);
    vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (;;) {
                if (pr.cancel) { InterlockedExchange(&cancel, TRUE); return; }
                size_t i = next++;
                if (i >= jobs.size()) return;
                if (RunJob(jobs[i], pr, (BOOL*)&cancel)) ok[i] = 1;
            }
        });
    for (auto& t : pool) t.join();
    out.cancelled = pr.cancel;

    for (size_t i = 0; i < jobs.size(); ++i) {
        const Job& j = jobs[i];
        if (!ok[i]) {
            if (!out.cancelled) out.failed.emplace_back(j.src, ParentOf(j.dst));
            continue;
        }
        ++out.files;
        // a move onto another volume: delete the source once its copy exists and has the same size
        if (move && j.op == Op::Copy) {
            Info ds = Stat(j.dst);
            if (ds.attr != INVALID_FILE_ATTRIBUTES && ds.size == j.size) DeleteSource(j.src);
        }
    }
    for (auto& [src, dst, attr] : p.newDirs)  // folder attributes once their contents are in
        if (attr != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(Long(dst).c_str(), attr);
    if (move) {  // emptied source folders, deepest first; a folder with something left stays
        std::sort(p.srcDirs.begin(), p.srcDirs.end(), [](const wstring& a, const wstring& b) { return a.size() > b.size(); });
        for (const auto& d : p.srcDirs) {
            DWORD a = GetFileAttributesW(Long(d).c_str());
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(Long(d).c_str(), a & ~FILE_ATTRIBUTE_READONLY);
            if (!RemoveDirectoryW(Long(d).c_str()) && a != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(Long(d).c_str(), a);
        }
    }
    out.whole.insert(out.whole.end(), p.whole.begin(), p.whole.end());
    return out;
}
}  // namespace fxp::fastcopy
