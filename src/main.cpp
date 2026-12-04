#include <windows.h>
#include <commdlg.h>

#include <cstdint>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "Comdlg32.lib")

namespace
{
constexpr wchar_t kWindowClassName[] = L"Project139MainWindow";
constexpr wchar_t kWindowTitle[] = L"Project139 - HDF / VHD Manager";

constexpr int ID_FILE_CREATE = 1001;
constexpr int ID_FILE_OPEN = 1002;
constexpr int ID_FILE_CLOSE = 1003;
constexpr int ID_FILE_SAVE = 1004;
constexpr int ID_FILE_SAVE_AS = 1005;
constexpr int ID_FILE_EXIT = 1006;
constexpr int ID_HELP_ABOUT = 1101;

constexpr std::uint64_t kSectorSize = 512;
constexpr std::uint64_t kRsIdeHeaderSize = 0x80;

HWND g_imagesPanel = nullptr;
HWND g_diskInfoPanel = nullptr;
HWND g_partitionsPanel = nullptr;
HWND g_contentsList = nullptr;
HWND g_statusBar = nullptr;

struct PartitionInfo
{
    unsigned index = 0;
    BYTE type = 0;
    BYTE bootFlag = 0;
    std::uint32_t firstLba = 0;
    std::uint32_t sectorCount = 0;
};

struct DiskImage
{
    HANDLE file = INVALID_HANDLE_VALUE;
    std::wstring path;
    std::wstring format;
    std::uint64_t fileSize = 0;
    std::uint64_t dataOffset = 0;
    std::uint64_t sectorCount = 0;
    bool hasMbr = false;
    std::vector<PartitionInfo> partitions;

    bool IsOpen() const { return file != INVALID_HANDLE_VALUE; }
};

DiskImage g_image;

struct FatItem { std::wstring name; bool dir=false; std::uint16_t cluster=0; std::uint32_t size=0; };
struct FatState {
 bool mounted=false, root=true;
 std::uint64_t volumeOffset=0;
 std::uint32_t fatStart=0, rootStart=0, rootSectors=0, dataStart=0, total=0;
 std::uint16_t rootEntries=0, sectorsPerFat=0;
 std::uint8_t spc=0, fats=0;
 std::uint16_t current=0;
 std::wstring path=L"\\";
 std::vector<std::pair<std::uint16_t,std::wstring>> parents;
 std::vector<FatItem> items;
};
FatState g_fat;

bool FatMount(const PartitionInfo& p);
void FatRefresh();

std::wstring FileNameOnly(const std::wstring& path)
{
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring HexValue(std::uint64_t value, unsigned width)
{
    std::wostringstream out;
    out << L"0x" << std::uppercase << std::hex
        << std::setw(width) << std::setfill(L'0') << value;
    return out.str();
}

std::uint32_t ReadLe32(const BYTE* p)
{
    return static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16)
        | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::wstring PartitionTypeName(BYTE type)
{
    switch (type)
    {
    case 0x01: return L"FAT12";
    case 0x04: return L"FAT16 (<32 MB)";
    case 0x06: return L"FAT16";
    case 0x0B: return L"FAT32";
    case 0x0C: return L"FAT32 (LBA)";
    case 0x0E: return L"FAT16 (LBA)";
    case 0x07: return L"NTFS / exFAT";
    case 0x82: return L"Linux swap";
    case 0x83: return L"Linux";
    case 0xEE: return L"GPT protective";
    default: return type == 0 ? L"Empty" : L"Unknown";
    }
}

bool ReadAt(HANDLE file, std::uint64_t offset, void* buffer, DWORD bytes)
{
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
        return false;

    DWORD readBytes = 0;
    return ReadFile(file, buffer, bytes, &readBytes, nullptr) && readBytes == bytes;
}

void SetPanelText(HWND panel, const std::wstring& text)
{
    if (panel)
        SetWindowTextW(panel, text.c_str());
}

void UpdateEmptyUi()
{
    SetPanelText(g_imagesPanel, L"  Attached images\r\n\r\n  No image is open.");
    SetPanelText(g_diskInfoPanel,
        L"  Disk information\r\n\r\n  File: -\r\n  Format: -\r\n"
        L"  Data offset: -\r\n  Capacity: -\r\n  Sector size: 512 bytes\r\n"
        L"  Total sectors: -\r\n  MBR: -");
    SetPanelText(g_partitionsPanel,
        L"  Partitions\r\n\r\n  Open a disk image to inspect its partition table.");
    SetPanelText(g_statusBar, L"Ready  |  No image  |  Read-only");
    if (g_contentsList) SendMessageW(g_contentsList, LB_RESETCONTENT, 0, 0);
}

void UpdateImageUi()
{
    if (!g_image.IsOpen())
    {
        UpdateEmptyUi();
        return;
    }

    std::wostringstream images;
    images << L"  Attached images\r\n\r\n  " << FileNameOnly(g_image.path)
           << L"\r\n\r\n  [Active]";
    SetPanelText(g_imagesPanel, images.str());

    const double capacityMiB =
        static_cast<double>(g_image.sectorCount * kSectorSize) / (1024.0 * 1024.0);

    std::wostringstream info;
    info << L"  Disk information\r\n\r\n"
         << L"  File: " << FileNameOnly(g_image.path) << L"\r\n"
         << L"  Format: " << g_image.format << L"\r\n"
         << L"  Data offset: " << HexValue(g_image.dataOffset, 8) << L"\r\n"
         << L"  File size: " << g_image.fileSize << L" bytes\r\n"
         << L"  Capacity: " << std::fixed << std::setprecision(2)
         << capacityMiB << L" MiB\r\n"
         << L"  Sector size: 512 bytes\r\n"
         << L"  Total sectors: " << g_image.sectorCount << L"\r\n"
         << L"  MBR: " << (g_image.hasMbr ? L"Valid signature (55AA)" : L"Not detected");
    SetPanelText(g_diskInfoPanel, info.str());

    std::wostringstream partitions;
    partitions << L"  Partitions\r\n\r\n";
    if (!g_image.hasMbr)
    {
        partitions << L"  No valid MBR signature at virtual LBA 0.";
    }
    else if (g_image.partitions.empty())
    {
        partitions << L"  MBR is present, but no partition entries were found.";
    }
    else
    {
        partitions << L"  #   Type                 Start LBA       Sectors       Size MiB\r\n"
                   << L"  ----------------------------------------------------------------\r\n";
        for (const PartitionInfo& p : g_image.partitions)
        {
            const double sizeMiB =
                static_cast<double>(p.sectorCount) * kSectorSize / (1024.0 * 1024.0);
            partitions << L"  " << p.index << L"   "
                       << std::left << std::setw(20) << PartitionTypeName(p.type)
                       << std::right << std::setw(12) << p.firstLba
                       << std::setw(14) << p.sectorCount
                       << std::setw(13) << std::fixed << std::setprecision(2)
                       << sizeMiB << L"\r\n";
        }
    }
    SetPanelText(g_partitionsPanel, partitions.str());

    g_fat = FatState{};
    bool fatFound = false;
    for (const PartitionInfo& p : g_image.partitions)
        if ((p.type == 0x04 || p.type == 0x06 || p.type == 0x0E) && FatMount(p)) { fatFound = true; break; }
    if (fatFound) FatRefresh();
    else if (g_contentsList) {
        SendMessageW(g_contentsList, LB_RESETCONTENT, 0, 0);
        SendMessageW(g_contentsList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"No supported FAT16 partition found."));
    }

    SetPanelText(g_statusBar,
        L"Ready  |  " + g_image.format + L"  |  LBA: 0  |  Read-only inspection");
}



std::uint16_t Le16(const BYTE* p) { return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1])<<8)); }
std::uint64_t FatOffset(std::uint32_t sector) { return g_image.dataOffset+g_fat.volumeOffset+static_cast<std::uint64_t>(sector)*512; }
std::wstring FatName(const BYTE* e) {
 std::wstring n, x;
 for(int i=0;i<8 && e[i]!=' ';++i) n.push_back(static_cast<wchar_t>(e[i]));
 for(int i=8;i<11 && e[i]!=' ';++i) x.push_back(static_cast<wchar_t>(e[i]));
 if(!x.empty()) n+=L"."+x;
 return n;
}
bool FatChain(std::uint16_t first,std::vector<std::uint16_t>& chain) {
 chain.clear(); if(first<2 || !g_fat.spc) return false;
 std::uint32_t limit=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 std::uint16_t cl=first;
 for(std::uint32_t i=0;i<limit;++i) {
  if(cl>=0xFFF8) return !chain.empty();
  if(cl<2 || cl==0xFFF7 || cl>limit+1) return false;
  chain.push_back(cl);
  BYTE b[2]{};
  if(!ReadAt(g_image.file,FatOffset(g_fat.fatStart)+static_cast<std::uint64_t>(cl)*2,b,2)) return false;
  cl=Le16(b);
 }
 return false;
}
bool FatReadDir(bool root,std::uint16_t first) {
 std::vector<BYTE> data;
 if(root) {
  data.resize(static_cast<std::size_t>(g_fat.rootSectors)*512);
  if(!ReadAt(g_image.file,FatOffset(g_fat.rootStart),data.data(),static_cast<DWORD>(data.size()))) return false;
 } else {
  std::vector<std::uint16_t> chain;
  if(!FatChain(first,chain)) return false;
  std::size_t cb=static_cast<std::size_t>(g_fat.spc)*512;
  if(cb==0 || chain.size()>65536/cb) return false;
  data.resize(cb*chain.size());
  for(std::size_t i=0;i<chain.size();++i) {
   std::uint32_t sec=g_fat.dataStart+(chain[i]-2)*g_fat.spc;
   if(!ReadAt(g_image.file,FatOffset(sec),data.data()+i*cb,static_cast<DWORD>(cb))) return false;
  }
 }
 g_fat.items.clear();
 for(std::size_t o=0;o+32<=data.size();o+=32) {
  const BYTE* e=data.data()+o;
  if(e[0]==0) break;
  if(e[0]==0xE5 || e[11]==0x0F || (e[11]&0x08)) continue;
  FatItem it; it.name=FatName(e); it.dir=(e[11]&0x10)!=0;
  it.cluster=Le16(e+26); it.size=ReadLe32(e+28);
  if(it.name.empty() || it.name==L"." || it.name==L"..") continue;
  g_fat.items.push_back(std::move(it));
 }
 g_fat.root=root; g_fat.current=root?0:first;
 return true;
}
bool FatMount(const PartitionInfo& p) {
 BYTE b[512]{};
 std::uint64_t vo=static_cast<std::uint64_t>(p.firstLba)*512;
 if(!ReadAt(g_image.file,g_image.dataOffset+vo,b,512) || b[510]!=0x55 || b[511]!=0xAA) return false;
 FatState s; s.volumeOffset=vo;
 std::uint16_t bps=Le16(b+11), reserved=Le16(b+14);
 s.spc=b[13]; s.fats=b[16]; s.rootEntries=Le16(b+17); s.sectorsPerFat=Le16(b+22);
 s.total=Le16(b+19); if(!s.total) s.total=ReadLe32(b+32);
 if(bps!=512 || !s.spc || (s.spc&(s.spc-1)) || !reserved || !s.fats || !s.sectorsPerFat || !s.rootEntries || !s.total || s.total>p.sectorCount) return false;
 s.fatStart=reserved; s.rootStart=reserved+static_cast<std::uint32_t>(s.fats)*s.sectorsPerFat;
 s.rootSectors=(static_cast<std::uint32_t>(s.rootEntries)*32+511)/512;
 s.dataStart=s.rootStart+s.rootSectors;
 if(s.dataStart>=s.total) return false;
 std::uint32_t clusters=(s.total-s.dataStart)/s.spc;
 if(clusters<4085 || clusters>=65525) return false;
 s.mounted=true; g_fat=std::move(s);
 return FatReadDir(true,0);
}
void FatRefresh() {
 if(!g_contentsList) return;
 SendMessageW(g_contentsList,LB_RESETCONTENT,0,0);
 std::wstring heading=L"Location: "+g_fat.path;
 SendMessageW(g_contentsList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(heading.c_str()));
 if(!g_fat.root) SendMessageW(g_contentsList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"[..] Parent directory"));
 for(const auto& it:g_fat.items) {
  std::wstring line=it.dir?L"[DIR]  ":L"[FILE] ";
  line+=it.name;
  if(!it.dir) line+=L"   ("+std::to_wstring(it.size)+L" bytes)";
  SendMessageW(g_contentsList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(line.c_str()));
 }
}
void FatDoubleClick(HWND hwnd) {
 LRESULT sel=SendMessageW(g_contentsList,LB_GETCURSEL,0,0); if(sel==LB_ERR) return;
 wchar_t buf[1024]{}; SendMessageW(g_contentsList,LB_GETTEXT,sel,reinterpret_cast<LPARAM>(buf));
 std::wstring line(buf);
 if(line.rfind(L"[..]",0)==0) {
  if(g_fat.parents.empty()) return;
  auto p=g_fat.parents.back(); g_fat.parents.pop_back();
  if(FatReadDir(p.first==0,p.first)) { g_fat.path=p.second; FatRefresh(); }
  return;
 }
 bool dir=line.rfind(L"[DIR]  ",0)==0, file=line.rfind(L"[FILE] ",0)==0;
 if(!dir && !file) return;
 std::size_t start=7, end=file?line.find(L"   (",start):std::wstring::npos;
 std::wstring name=line.substr(start,end==std::wstring::npos?end:end-start);
 auto it=std::find_if(g_fat.items.begin(),g_fat.items.end(),[&](const FatItem& x){return x.name==name;});
 if(it==g_fat.items.end()) return;
 if(it->dir) {
  auto cluster=it->cluster;
  g_fat.parents.emplace_back(g_fat.root?0:g_fat.current,g_fat.path);
  if(!FatReadDir(false,cluster)) { g_fat.parents.pop_back(); MessageBoxW(hwnd,L"Cannot read directory (invalid FAT cluster chain).",kWindowTitle,MB_OK|MB_ICONWARNING); return; }
  g_fat.path+=(g_fat.path==L"\\"?L"":L"\\")+name; FatRefresh();
 } else {
  std::wostringstream msg; msg<<L"File: "<<it->name<<L"\r\nSize: "<<it->size<<L" bytes\r\nFirst cluster: "<<it->cluster<<L"\r\n\r\nFile data preview will be added next.";
  MessageBoxW(hwnd,msg.str().c_str(),kWindowTitle,MB_OK|MB_ICONINFORMATION);
 }
}

void CloseImage()
{
    if (g_image.IsOpen())
        CloseHandle(g_image.file);
    g_image = DiskImage{};
    g_fat = FatState{};
    if (g_contentsList) SendMessageW(g_contentsList, LB_RESETCONTENT, 0, 0);
    UpdateImageUi();
}

bool LoadImage(const std::wstring& path, std::wstring& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = L"Cannot open the selected file. Windows error: "
            + std::to_wstring(GetLastError());
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0)
    {
        error = L"Cannot determine the image file size.";
        CloseHandle(file);
        return false;
    }

    const std::uint64_t fileSize = static_cast<std::uint64_t>(size.QuadPart);
    if (fileSize < kSectorSize)
    {
        error = L"The file is smaller than one 512-byte sector.";
        CloseHandle(file);
        return false;
    }

    BYTE prefix[8]{};
    const DWORD prefixBytes = static_cast<DWORD>(
        fileSize < sizeof(prefix) ? fileSize : sizeof(prefix));
    if (!ReadAt(file, 0, prefix, prefixBytes))
    {
        error = L"Cannot read the beginning of the image.";
        CloseHandle(file);
        return false;
    }

    const bool isRsIde = prefixBytes >= 6
        && prefix[0] == 'R' && prefix[1] == 'S' && prefix[2] == '-'
        && prefix[3] == 'I' && prefix[4] == 'D' && prefix[5] == 'E';

    const std::uint64_t dataOffset = isRsIde ? kRsIdeHeaderSize : 0;
    if (fileSize < dataOffset + kSectorSize)
    {
        error = L"The RS-IDE file does not contain a complete virtual disk sector.";
        CloseHandle(file);
        return false;
    }

    const std::uint64_t dataBytes = fileSize - dataOffset;
    const std::uint64_t sectorCount = dataBytes / kSectorSize;
    if (sectorCount == 0)
    {
        error = L"The image contains no complete 512-byte sectors.";
        CloseHandle(file);
        return false;
    }

    BYTE mbr[kSectorSize]{};
    if (!ReadAt(file, dataOffset, mbr, sizeof(mbr)))
    {
        error = L"Cannot read virtual disk sector 0.";
        CloseHandle(file);
        return false;
    }

    DiskImage candidate;
    candidate.file = file;
    candidate.path = path;
    candidate.format = isRsIde ? L"RS-IDE container (read-only)" : L"RAW image";
    candidate.fileSize = fileSize;
    candidate.dataOffset = dataOffset;
    candidate.sectorCount = sectorCount;
    candidate.hasMbr = mbr[510] == 0x55 && mbr[511] == 0xAA;

    if (candidate.hasMbr)
    {
        for (unsigned i = 0; i < 4; ++i)
        {
            const BYTE* entry = mbr + 446 + i * 16;
            PartitionInfo p;
            p.index = i + 1;
            p.bootFlag = entry[0];
            p.type = entry[4];
            p.firstLba = ReadLe32(entry + 8);
            p.sectorCount = ReadLe32(entry + 12);

            if (p.type == 0 || p.sectorCount == 0)
                continue;

            const std::uint64_t endLba =
                static_cast<std::uint64_t>(p.firstLba) + p.sectorCount;
            if (endLba > candidate.sectorCount)
                continue;

            candidate.partitions.push_back(p);
        }
    }

    CloseImage();
    g_image = std::move(candidate);
    UpdateImageUi();
    return true;
}

void OpenImageDialog(HWND hwnd)
{
    wchar_t fileName[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = hwnd;
    dialog.lpstrFilter =
        L"Disk images (*.hdf;*.img;*.raw;*.vhd)\0*.hdf;*.img;*.raw;*.vhd\0"
        L"All files (*.*)\0*.*\0";
    dialog.lpstrFile = fileName;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    dialog.lpstrTitle = L"Open disk image";

    if (!GetOpenFileNameW(&dialog))
        return;

    std::wstring error;
    if (!LoadImage(fileName, error))
        MessageBoxW(hwnd, error.c_str(), kWindowTitle, MB_OK | MB_ICONERROR);
}

HMENU CreateMainMenu()
{
    HMENU menu = CreateMenu();
    HMENU fileMenu = CreatePopupMenu();
    HMENU helpMenu = CreatePopupMenu();

    AppendMenuW(fileMenu, MF_STRING, ID_FILE_CREATE, L"&Create image...");
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_OPEN, L"&Open image...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_CLOSE, L"&Close image");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING | MF_GRAYED, ID_FILE_SAVE, L"&Save");
    AppendMenuW(fileMenu, MF_STRING | MF_GRAYED, ID_FILE_SAVE_AS, L"Save &As...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_EXIT, L"E&xit");

    AppendMenuW(helpMenu, MF_STRING, ID_HELP_ABOUT, L"&About Project139");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"&Help");
    return menu;
}

HWND CreatePanel(HWND parent, const wchar_t* title, int id)
{
    return CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"STATIC",
        title,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | SS_LEFT | SS_NOPREFIX,
        0, 0, 100, 100,
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr),
        nullptr
    );
}

void LayoutChildren(HWND hwnd)
{
    RECT client{};
    GetClientRect(hwnd, &client);

    const int margin = 10;
    const int gap = 8;
    const int statusHeight = 24;
    const int leftWidth = 250;
    const int topHeight = 190;
    const int partitionHeight = 145;
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int contentHeight = height - statusHeight - margin * 2 - gap;
    const int rightX = margin + leftWidth + gap;
    const int rightWidth = width - rightX - margin;
    const int bottomY = margin + topHeight + gap;
    const int bottomHeight = contentHeight - topHeight - gap;

    MoveWindow(g_imagesPanel, margin, margin, leftWidth, contentHeight, TRUE);
    MoveWindow(g_diskInfoPanel, rightX, margin, rightWidth, topHeight, TRUE);
    MoveWindow(g_partitionsPanel, rightX, bottomY, rightWidth, partitionHeight, TRUE);
    MoveWindow(g_contentsList, rightX, bottomY + partitionHeight + gap, rightWidth, bottomHeight - partitionHeight - gap, TRUE);
    MoveWindow(g_statusBar, margin, height - statusHeight - 4,
        width - margin * 2, statusHeight, TRUE);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        g_imagesPanel = CreatePanel(hwnd, L"  Attached images\r\n\r\n  No image is open.", 2001);
        g_diskInfoPanel = CreatePanel(hwnd, L"  Disk information", 2002);
        g_partitionsPanel = CreatePanel(hwnd, L"  Partitions", 2003);
        g_contentsList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(2004),
            GetModuleHandleW(nullptr), nullptr);
        g_statusBar = CreateWindowExW(
            0, L"STATIC", L"Ready  |  No image  |  LBA: -",
            WS_CHILD | WS_VISIBLE | WS_BORDER | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 100, 24, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr
        );
        UpdateEmptyUi();
        LayoutChildren(hwnd);
        return 0;

    case WM_SIZE:
        LayoutChildren(hwnd);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == 2004 && HIWORD(wParam) == LBN_DBLCLK) { FatDoubleClick(hwnd); return 0; }
        switch (LOWORD(wParam))
        {
        case ID_FILE_CREATE:
            MessageBoxW(hwnd, L"Image creation will be implemented in a later stage.",
                kWindowTitle, MB_OK | MB_ICONINFORMATION);
            return 0;
        case ID_FILE_OPEN:
            OpenImageDialog(hwnd);
            return 0;
        case ID_FILE_CLOSE:
            CloseImage();
            return 0;
        case ID_FILE_SAVE:
        case ID_FILE_SAVE_AS:
            MessageBoxW(hwnd, L"Image inspection is currently read-only. No data is modified.",
                kWindowTitle, MB_OK | MB_ICONINFORMATION);
            return 0;
        case ID_FILE_EXIT:
            DestroyWindow(hwnd);
            return 0;
        case ID_HELP_ABOUT:
            MessageBoxW(hwnd,
                L"Project139 - HDF / VHD Manager\r\n"
                L"Stage: RAW / RS-IDE and FAT16 read-only browsing\r\n"
                L"MBR partition table and FAT16 directory browsing.",
                kWindowTitle, MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        break;

    case WM_DESTROY:
        CloseImage();
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);

    if (!RegisterClassExW(&windowClass))
        return static_cast<int>(GetLastError());

    HWND hwnd = CreateWindowExW(
        0, kWindowClassName, kWindowTitle, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
        nullptr, nullptr, instance, nullptr
    );

    if (!hwnd)
        return static_cast<int>(GetLastError());

    SetMenu(hwnd, CreateMainMenu());
    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    return static_cast<int>(message.wParam);
}
