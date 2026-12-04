#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <windowsx.h>
#include <cwctype>
#include <cwchar>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>

#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <array>
#include <iterator>
#include <map>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Comctl32.lib")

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
constexpr std::uint64_t kRsIdeScanLimit = 64 * 1024;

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
    std::uint64_t originalFileSize = 0;
    std::uint64_t dataOffset = 0;
    std::uint64_t mbrOffset = 0;
    std::uint64_t sectorCount = 0;
    bool hasMbr = false;
    std::vector<PartitionInfo> partitions;

    bool IsOpen() const { return file != INVALID_HANDLE_VALUE; }
};

DiskImage g_image;
std::map<std::uint64_t, std::array<BYTE,512>> g_overlay;
bool g_dirty=false;
POINT g_dragStart{};
int g_dragIndex=LB_ERR;
bool g_dragStarted=false;

struct FatItem { std::wstring name; bool dir=false; std::uint32_t cluster=0; std::uint32_t size=0; std::array<BYTE,11> shortName{}; std::vector<std::uint64_t> entryOffsets; };
struct FatState {
 bool mounted=false, root=true, fat32=false;
 std::uint64_t volumeOffset=0, bpbOffset=0, partitionEntryOffset=0;
 std::uint32_t partitionStart=0, partitionSectors=0;
 std::uint32_t fatStart=0, rootStart=0, rootSectors=0, dataStart=0, total=0;
 std::uint32_t sectorsPerFat=0, rootCluster=0, current=0;
 std::uint16_t rootEntries=0;
 std::uint8_t spc=0, fats=0;
 std::wstring path=L"\\";
 std::vector<std::pair<std::uint32_t,std::wstring>> parents;
 std::vector<FatItem> items;
};
FatState g_fat;
std::wstring g_fatMountDiagnostic;

bool FatMount(const PartitionInfo& p);
void FatRefresh();
bool FatImportFile(const std::wstring&,std::wstring&,bool replaceExisting);
bool FatExportToTemp(const FatItem&,std::wstring&,std::wstring&);
bool SaveOverlay();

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

bool ImageReadAt(std::uint64_t off,void* buf,DWORD bytes) {
 if(!ReadAt(g_image.file,off,buf,bytes)) return false;
 BYTE* p=(BYTE*)buf; auto pos=off; DWORD left=bytes;
 while(left){
  if(pos<g_image.dataOffset)return false;
  const auto rel=pos-g_image.dataOffset; const auto sec=rel/512;
  const DWORD in=static_cast<DWORD>(rel%512),n=(std::min)(left,512-in);
  auto it=g_overlay.find(sec); if(it!=g_overlay.end()) std::memcpy(p,it->second.data()+in,n);
  p+=n;pos+=n;left-=n;
 } return true;
}
bool ImageWriteAt(std::uint64_t off,const void* buf,DWORD bytes) {
 const BYTE* p=(const BYTE*)buf; auto pos=off; DWORD left=bytes;
 while(left){
  if(pos<g_image.dataOffset)return false;
  const auto rel=pos-g_image.dataOffset; const auto sec=rel/512;
  const DWORD in=static_cast<DWORD>(rel%512),n=(std::min)(left,512-in);
  auto it=g_overlay.find(sec);
  if(it==g_overlay.end()){
   std::array<BYTE,512>b{};
   if(!ReadAt(g_image.file,g_image.dataOffset+sec*512,b.data(),512))return false;
   it=g_overlay.emplace(sec,b).first;
  }
  std::memcpy(it->second.data()+in,p,n);p+=n;pos+=n;left-=n;
 }g_dirty=true;return true;
}
bool SaveOverlay() {
 for(auto&e:g_overlay){
  LARGE_INTEGER p{};p.QuadPart=static_cast<LONGLONG>(g_image.dataOffset+e.first*512);
  if(!SetFilePointerEx(g_image.file,p,nullptr,FILE_BEGIN))return false;
  DWORD n=0;if(!WriteFile(g_image.file,e.second.data(),512,&n,nullptr)||n!=512)return false;
 }
 if(!FlushFileBuffers(g_image.file))return false;g_overlay.clear();g_dirty=false;g_image.originalFileSize=g_image.fileSize;return true;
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

void UpdateDiskPanels(){
 if(!g_image.IsOpen())return;
 const double capacityMiB=static_cast<double>(g_image.sectorCount*kSectorSize)/(1024.0*1024.0);
 std::wostringstream info;
 info<<L"  Disk information\r\n\r\n  File: "<<FileNameOnly(g_image.path)
     <<L"\r\n  Format: "<<g_image.format<<L"\r\n  Data offset: "<<HexValue(g_image.dataOffset,8)
     <<L"\r\n  File size: "<<g_image.fileSize<<L" bytes\r\n  Capacity: "<<std::fixed<<std::setprecision(2)
     <<capacityMiB<<L" MiB\r\n  Sector size: 512 bytes\r\n  Total sectors: "<<g_image.sectorCount
     <<L"\r\n  MBR: "<<(g_image.hasMbr?L"Valid signature (55AA)":L"Not detected");
 SetPanelText(g_diskInfoPanel,info.str());
 std::wostringstream parts;
 parts<<L"  Partitions\r\n\r\n";
 if(g_image.partitions.empty())parts<<L"  No partition entries were found.";
 else{
  parts<<L"  #   Type                 Start LBA       Sectors       Size MiB\r\n  ----------------------------------------------------------------\r\n";
  for(const auto& p:g_image.partitions){
   const double mib=static_cast<double>(p.sectorCount)*kSectorSize/(1024.0*1024.0);
   parts<<L"  "<<p.index<<L"   "<<std::left<<std::setw(20)<<PartitionTypeName(p.type)
        <<std::right<<std::setw(12)<<p.firstLba<<std::setw(14)<<p.sectorCount
        <<std::setw(13)<<std::fixed<<std::setprecision(2)<<mib<<L"\r\n";
  }
 }
 SetPanelText(g_partitionsPanel,parts.str());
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
    g_fatMountDiagnostic.clear();
    bool fatFound = false;
    for (const PartitionInfo& p : g_image.partitions)
        if ((p.type == 0x04 || p.type == 0x06 || p.type == 0x0E || p.type == 0x0B || p.type == 0x0C) && FatMount(p)) { fatFound = true; break; }
    if (fatFound) FatRefresh();
    else if (g_contentsList) {
        SendMessageW(g_contentsList, LB_RESETCONTENT, 0, 0);
        std::wostringstream diag;
        diag << L"No supported FAT16/FAT32 partition mounted.\r\n"
             << L"MBR file offset: " << HexValue(g_image.mbrOffset, 8) << L"\r\n"
             << L"Data offset: " << HexValue(g_image.dataOffset, 8) << L"\r\n"
             << L"FAT mount diagnostic: " << (g_fatMountDiagnostic.empty() ? L"No FAT partition candidate was attempted." : g_fatMountDiagnostic);
        const std::wstring message = diag.str();
        SendMessageW(g_contentsList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(message.c_str()));
    }

    SetPanelText(g_statusBar,L"Ready  |  "+g_image.format+L"  |  "+(g_dirty?L"Modified - File > Save":L"FAT16/FAT32 - drag files in/out"));
}



std::uint16_t Le16(const BYTE* p) { return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1])<<8)); }
std::uint64_t FatOffset(std::uint32_t sector) { return g_image.dataOffset+g_fat.volumeOffset+static_cast<std::uint64_t>(sector)*512; }
std::wstring FatName(const BYTE* e) {
 std::wstring n,x;for(int i=0;i<8&&e[i]!=' ';++i)n.push_back(static_cast<wchar_t>(e[i]));
 for(int i=8;i<11&&e[i]!=' ';++i)x.push_back(static_cast<wchar_t>(e[i]));
 if(!x.empty())n+=L"."+x;if(!n.empty()&&n[0]==0x05)n[0]=0xE5;return n;
}
BYTE FatLfnChecksum(const BYTE n[11]){BYTE s=0;for(unsigned i=0;i<11;++i)s=static_cast<BYTE>(((s&1)?0x80:0)+(s>>1)+n[i]);return s;}
std::wstring FatDecodeLfn(const std::vector<std::array<BYTE,32>>& entries,const BYTE shortName[11]){
 if(entries.empty())return {};std::array<wchar_t,260> chars{};chars.fill(0xFFFF);
 static const unsigned at[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
 for(const auto& e:entries){if(e[11]!=0x0F||e[13]!=FatLfnChecksum(shortName))return {};unsigned ord=e[0]&0x1F;if(!ord||ord>20)return {};
  for(unsigned j=0;j<13;++j)chars[(ord-1)*13+j]=static_cast<wchar_t>(Le16(e.data()+at[j]));}
 std::wstring out;for(wchar_t c:chars){if(c==0||c==0xFFFF)break;out.push_back(c);}return out;
}
bool FatChain(std::uint32_t first,std::vector<std::uint32_t>& chain) {
 chain.clear(); if(first<2 || !g_fat.spc) return false;
 const std::uint32_t limit=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 std::uint32_t cl=first;
 for(std::uint32_t i=0;i<limit;++i) {
  if(g_fat.fat32 ? cl>=0x0FFFFFF8u : cl>=0xFFF8u) return !chain.empty();
  if(cl<2 || (g_fat.fat32 ? cl==0x0FFFFFF7u : cl==0xFFF7u) || cl>limit+1) return false;
  chain.push_back(cl); BYTE b[4]{};
  const std::uint32_t entrySize=g_fat.fat32?4u:2u;
  if(!ImageReadAt(FatOffset(g_fat.fatStart)+static_cast<std::uint64_t>(cl)*entrySize,b,entrySize)) return false;
  cl=g_fat.fat32?(ReadLe32(b)&0x0FFFFFFFu):Le16(b);
 }
 return false;
}
bool FatReadDir(bool root,std::uint32_t first) {
 std::vector<BYTE> data;
 if(root && !g_fat.fat32) {
  data.resize(static_cast<std::size_t>(g_fat.rootSectors)*512);
  if(!ImageReadAt(FatOffset(g_fat.rootStart),data.data(),static_cast<DWORD>(data.size()))) return false;
 } else {
  const std::uint32_t startCluster=root?g_fat.rootCluster:first;
  std::vector<std::uint32_t> chain;
  if(!FatChain(startCluster,chain)) return false;
  const std::size_t cb=static_cast<std::size_t>(g_fat.spc)*512;
  if(cb==0 || chain.size()>64u*1024u*1024u/cb) return false;
  data.resize(cb*chain.size());
  for(std::size_t i=0;i<chain.size();++i) {
   const std::uint32_t sec=g_fat.dataStart+(chain[i]-2)*g_fat.spc;
   if(!ImageReadAt(FatOffset(sec),data.data()+i*cb,static_cast<DWORD>(cb))) return false;
  }
 }
 g_fat.items.clear();std::vector<std::array<BYTE,32>> lfn;std::vector<std::uint64_t> lfnOffsets;
 std::vector<std::uint64_t> slotOffsets;
 if(root&&!g_fat.fat32){for(std::size_t o=0;o<data.size();o+=32)slotOffsets.push_back(FatOffset(g_fat.rootStart)+o);}
 else {const std::uint32_t startCluster=root?g_fat.rootCluster:first;std::vector<std::uint32_t> dirChain;if(!FatChain(startCluster,dirChain))return false;const std::size_t per=static_cast<std::size_t>(g_fat.spc)*512/32;for(auto c:dirChain){const auto base=FatOffset(g_fat.dataStart+(c-2)*g_fat.spc);for(std::size_t j=0;j<per;++j)slotOffsets.push_back(base+j*32);}}
 for(std::size_t o=0;o+32<=data.size();o+=32) {
  const BYTE* e=data.data()+o;
  if(e[0]==0) break;
  if(e[0]==0xE5){lfn.clear();lfnOffsets.clear();continue;}
  if(e[11]==0x0F){std::array<BYTE,32> q{};memcpy(q.data(),e,32);if(e[0]&0x40){lfn.clear();lfnOffsets.clear();}lfn.push_back(q);lfnOffsets.push_back(slotOffsets[o/32]);continue;}
  if(e[11]&0x08){lfn.clear();lfnOffsets.clear();continue;}
  FatItem it;it.name=FatDecodeLfn(lfn,e);if(it.name.empty())it.name=FatName(e);it.entryOffsets=lfnOffsets;it.entryOffsets.push_back(slotOffsets[o/32]);lfn.clear();lfnOffsets.clear();
  memcpy(it.shortName.data(),e,11);it.dir=(e[11]&0x10)!=0;it.cluster=Le16(e+26);
  if(g_fat.fat32)it.cluster|=static_cast<std::uint32_t>(Le16(e+20))<<16;
  it.size=ReadLe32(e+28);
  if(it.name.empty()||it.name==L"."||it.name==L"..")continue;
  g_fat.items.push_back(std::move(it));
 }
 g_fat.root=root; g_fat.current=root?(g_fat.fat32?g_fat.rootCluster:0):first;
 return true;
}
bool FatMount(const PartitionInfo& p) {
 auto fail=[](const std::wstring& why){ g_fatMountDiagnostic=why; return false; };
 BYTE b[512]{};
 const std::uint64_t vo=static_cast<std::uint64_t>(p.firstLba)*kSectorSize;
 const std::uint64_t bpbFileOffset=g_image.dataOffset+vo;
 if(!ImageReadAt(bpbFileOffset,b,512)) {
  std::wostringstream d; d<<L"Cannot read partition boot sector at file offset "<<HexValue(bpbFileOffset,8)<<L".";
  return fail(d.str());
 }
 if(b[510]!=0x55 || b[511]!=0xAA) {
  std::wostringstream d; d<<L"No 55AA signature at partition boot sector "<<HexValue(bpbFileOffset,8)
    <<L" (found "<<HexValue(b[510],2)<<L" "<<HexValue(b[511],2)<<L").";
  return fail(d.str());
 }
 FatState s; s.volumeOffset=vo; s.bpbOffset=bpbFileOffset;
 s.partitionStart=p.firstLba; s.partitionSectors=p.sectorCount;
 s.partitionEntryOffset=g_image.mbrOffset+446+static_cast<std::uint64_t>(p.index-1)*16;
 const std::uint16_t bps=Le16(b+11), reserved=Le16(b+14);
 s.spc=b[13]; s.fats=b[16]; s.rootEntries=Le16(b+17);
 const std::uint16_t fat16=Le16(b+22);
 s.total=Le16(b+19); if(!s.total) s.total=ReadLe32(b+32);
 s.fat32=(s.rootEntries==0 && fat16==0 && ReadLe32(b+36)!=0);
 s.sectorsPerFat=s.fat32?ReadLe32(b+36):fat16;
 if(s.fat32) s.rootCluster=ReadLe32(b+44)&0x0FFFFFFFu;
 if(bps!=512 || !s.spc || (s.spc&(s.spc-1)) || !reserved || !s.fats || !s.sectorsPerFat || !s.total || s.total>p.sectorCount) {
  std::wostringstream d; d<<L"Invalid BPB: BPS="<<bps<<L", SPC="<<static_cast<unsigned>(s.spc)
   <<L", Reserved="<<reserved<<L", FATs="<<static_cast<unsigned>(s.fats)
   <<L", FAT sectors="<<s.sectorsPerFat<<L", Total="<<s.total
   <<L", Partition sectors="<<p.sectorCount<<L".";
  return fail(d.str());
 }
 if(!s.fat32 && !s.rootEntries) return fail(L"FAT16 BPB has zero root-directory entries.");
 s.fatStart=reserved; s.rootStart=reserved+static_cast<std::uint32_t>(s.fats)*s.sectorsPerFat;
 s.rootSectors=(static_cast<std::uint32_t>(s.rootEntries)*32+511)/512;
 s.dataStart=s.rootStart+(s.fat32?0:s.rootSectors);
 if(s.dataStart>=s.total || (s.fat32 && s.rootCluster<2)) {
  std::wostringstream d; d<<L"Invalid FAT layout: dataStart="<<s.dataStart<<L", total="<<s.total
   <<L", FAT32 root cluster="<<s.rootCluster<<L".";
  return fail(d.str());
 }
 const std::uint32_t clusters=(s.total-s.dataStart)/s.spc;
 if(s.fat32 ? clusters<65525 : (clusters<4085 || clusters>=65525)) {
  std::wostringstream d; d<<(s.fat32?L"FAT32 cluster count below 65525: ":L"FAT16 cluster count outside 4085..65524: ")<<clusters<<L".";
  return fail(d.str());
 }
 const std::uint64_t fatEntries=static_cast<std::uint64_t>(s.sectorsPerFat)*512/(s.fat32?4:2);
 if(fatEntries<static_cast<std::uint64_t>(clusters)+2) {
  std::wostringstream d; d<<L"FAT too small: entries="<<fatEntries<<L", required="<<(static_cast<std::uint64_t>(clusters)+2)<<L".";
  return fail(d.str());
 }
 s.mounted=true; g_fat=std::move(s);
 if(!FatReadDir(true,0)) return fail(L"BPB passed validation, but root directory/FAT chain read failed.");
 g_fatMountDiagnostic=L"Mounted successfully.";
 return true;
}
bool FatCountFree32(size_t& count);
bool FatUpdateFsInfo(std::wstring& error){
 if(!g_fat.fat32)return true;
 BYTE boot[512]{};if(!ImageReadAt(g_fat.bpbOffset,boot,512)){error=L"Cannot read FAT32 BPB for FSInfo update.";return false;}
 const uint16_t backup=Le16(boot+50),fsSector=Le16(boot+48),reserved=Le16(boot+14);
 if(!fsSector||fsSector>=reserved)return true;
 const uint32_t clusters=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 size_t freeEntries=0;if(!FatCountFree32(freeEntries)){error=L"Cannot scan FAT32 allocation table for FSInfo.";return false;}
 const uint32_t freeCount=static_cast<uint32_t>(freeEntries);
 const uint32_t next=0xFFFFFFFFu;
 auto update=[&](uint64_t off){
  BYTE fs[512]{};if(!ImageReadAt(off,fs,512))return false;
  if(ReadLe32(fs)!=0x41615252u||ReadLe32(fs+484)!=0x61417272u||ReadLe32(fs+508)!=0xAA550000u)return true;
  BYTE q[4]{static_cast<BYTE>(freeCount),static_cast<BYTE>(freeCount>>8),static_cast<BYTE>(freeCount>>16),static_cast<BYTE>(freeCount>>24)};
  if(!ImageWriteAt(off+488,q,4))return false;
  q[0]=static_cast<BYTE>(next);q[1]=static_cast<BYTE>(next>>8);q[2]=static_cast<BYTE>(next>>16);q[3]=static_cast<BYTE>(next>>24);
  return ImageWriteAt(off+492,q,4);
 };
 if(!update(FatOffset(fsSector))){error=L"Cannot update FAT32 FSInfo.";return false;}
 if(backup&&backup+fsSector<reserved&&!update(FatOffset(backup+fsSector))){error=L"Cannot update backup FAT32 FSInfo.";return false;}
 (void)clusters;return true;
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
void FatDoubleClick(HWND hwnd)
{
    LRESULT sel=SendMessageW(g_contentsList,LB_GETCURSEL,0,0);
    if(sel==LB_ERR) return;
    wchar_t buf[1024]{};
    SendMessageW(g_contentsList,LB_GETTEXT,sel,reinterpret_cast<LPARAM>(buf));
    std::wstring line(buf);
    if(line.rfind(L"[..]",0)==0) {
        if(g_fat.parents.empty()) return;
        auto p=g_fat.parents.back(); g_fat.parents.pop_back();
        if(FatReadDir(p.first==0,p.first)) { g_fat.path=p.second; FatRefresh(); }
        return;
    }
    if(line.rfind(L"[DIR]  ",0)!=0) return;
    std::wstring name=line.substr(7);
    auto it=std::find_if(g_fat.items.begin(),g_fat.items.end(),[&](const FatItem& x){return x.dir&&x.name==name;});
    if(it==g_fat.items.end()) return;
    const auto cluster=it->cluster;
    g_fat.parents.emplace_back(g_fat.root?0:g_fat.current,g_fat.path);
    if(!FatReadDir(false,cluster)) {
        g_fat.parents.pop_back();
        MessageBoxW(hwnd,L"Cannot read directory.",kWindowTitle,MB_OK|MB_ICONWARNING);
        return;
    }
    g_fat.path+=(g_fat.path==L"\\"?L"":L"\\")+name;
    FatRefresh();
}


std::uint16_t FatGet(std::uint16_t c){BYTE b[2]{};if(!ImageReadAt(FatOffset(g_fat.fatStart)+(std::uint64_t)c*2,b,2))return 0xFFFF;return Le16(b);}
bool FatSet(std::uint16_t c,std::uint16_t v){BYTE b[2]{(BYTE)v,(BYTE)(v>>8)};for(unsigned f=0;f<g_fat.fats;++f)if(!ImageWriteAt(FatOffset(g_fat.fatStart+f*g_fat.sectorsPerFat)+(std::uint64_t)c*2,b,2))return false;return true;}
std::uint32_t FatGet32(std::uint32_t c){BYTE b[4]{};if(!ImageReadAt(FatOffset(g_fat.fatStart)+(std::uint64_t)c*4,b,4))return 0xFFFFFFFFu;return ReadLe32(b)&0x0FFFFFFFu;}
bool FatSet32(std::uint32_t c,std::uint32_t v){
 for(unsigned f=0;f<g_fat.fats;++f){
  const std::uint64_t off=FatOffset(g_fat.fatStart+f*g_fat.sectorsPerFat)+(std::uint64_t)c*4;
  BYTE old[4]{};if(!ImageReadAt(off,old,4))return false;
  const std::uint32_t value=(ReadLe32(old)&0xF0000000u)|(v&0x0FFFFFFFu);
  BYTE b[4]{(BYTE)value,(BYTE)(value>>8),(BYTE)(value>>16),(BYTE)(value>>24)};
  if(!ImageWriteAt(off,b,4))return false;
 }
 return true;
}
bool FatReadTable32(std::vector<BYTE>& table){
 const uint64_t bytes=static_cast<uint64_t>(g_fat.sectorsPerFat)*512;
 if(bytes>512ull*1024*1024)return false;
 try{table.resize(static_cast<size_t>(bytes));}catch(...){return false;}
 size_t pos=0;while(pos<table.size()){DWORD n=static_cast<DWORD>((std::min)(table.size()-pos,static_cast<size_t>(1<<20)));
  if(!ImageReadAt(FatOffset(g_fat.fatStart)+pos,table.data()+pos,n))return false;pos+=n;}
 return true;
}
bool FatCountFree32(size_t& freeCount){
 freeCount=0;std::vector<BYTE> table;if(!FatReadTable32(table))return false;
 const uint32_t clusters=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 for(uint32_t c=2;c<=clusters+1;++c)if((ReadLe32(table.data()+static_cast<size_t>(c)*4)&0x0FFFFFFFu)==0)++freeCount;
 return true;
}
bool FatAlloc32(std::size_t n,std::vector<std::uint32_t>& chain){
 chain.clear();if(!n)return true;std::vector<BYTE> table;if(!FatReadTable32(table))return false;
 const uint32_t clusters=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 for(uint32_t c=2;c<=clusters+1&&chain.size()<n;++c)if((ReadLe32(table.data()+static_cast<size_t>(c)*4)&0x0FFFFFFFu)==0)chain.push_back(c);
 if(chain.size()!=n){chain.clear();return false;}
 for(size_t i=0;i<chain.size();++i)if(!FatSet32(chain[i],i+1<chain.size()?chain[i+1]:0x0FFFFFFFu))return false;
 return true;
}
bool FatEnsureCapacity32(std::size_t requiredClusters,std::wstring& error){
 if(!g_fat.mounted||!g_fat.fat32||requiredClusters==0)return true;
 const uint32_t current=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 const uint64_t fatEntries=static_cast<uint64_t>(g_fat.sectorsPerFat)*128u;
 const uint32_t maxClusters=static_cast<uint32_t>((std::min<uint64_t>)(fatEntries>2?fatEntries-2:0,0x0FFFFFF5u));
 size_t freeCount=0;if(!FatCountFree32(freeCount)){error=L"Cannot scan FAT32 allocation table.";return false;}
 if(freeCount>=requiredClusters)return true;
 if(current>=maxClusters){error=L"FAT32 allocation table has no additional cluster entries.";return false;}
 const uint64_t missing=requiredClusters-freeCount;
 const uint32_t target=static_cast<uint32_t>((std::min<uint64_t>)(maxClusters,static_cast<uint64_t>(current)+missing+128u));
 if(target<static_cast<uint64_t>(current)+missing){error=L"FAT32 allocation table cannot describe the requested growth.";return false;}
 const uint64_t total64=static_cast<uint64_t>(g_fat.dataStart)+static_cast<uint64_t>(target)*g_fat.spc;
 if(total64>0xFFFFFFFFull){error=L"FAT32 volume exceeds the 32-bit BPB sector-count limit.";return false;}
 const uint32_t newTotal=static_cast<uint32_t>(total64);
 for(uint32_t c=current+2;c<=target+1;++c)if(!FatSet32(c,0)){error=L"Cannot initialize newly exposed FAT32 cluster entries.";return false;}
 const uint64_t newEnd=static_cast<uint64_t>(g_fat.partitionStart)+newTotal;
 uint64_t partitionLimit=0xFFFFFFFFull;
 for(const auto& p:g_image.partitions)if(p.firstLba>g_fat.partitionStart)partitionLimit=(std::min<uint64_t>)(partitionLimit,p.firstLba);
 if(newEnd>partitionLimit){error=L"Cannot grow FAT32: another partition occupies the following disk area.";return false;}
 const uint64_t newDiskSectors=(std::max<uint64_t>)(g_image.sectorCount,newEnd);
 if(newDiskSectors>g_image.sectorCount){
  const uint64_t newSize=g_image.dataOffset+newDiskSectors*512ull;
  LARGE_INTEGER end{};end.QuadPart=static_cast<LONGLONG>(newSize);
  if(!SetFilePointerEx(g_image.file,end,nullptr,FILE_BEGIN)||!SetEndOfFile(g_image.file)){error=L"Windows could not extend the disk-image file.";return false;}
  g_image.fileSize=newSize;g_image.sectorCount=newDiskSectors;
 }
 auto write32=[&](uint64_t off,uint32_t v){BYTE q[4]{static_cast<BYTE>(v),static_cast<BYTE>(v>>8),static_cast<BYTE>(v>>16),static_cast<BYTE>(v>>24)};return ImageWriteAt(off,q,4);};
 if(!write32(g_fat.partitionEntryOffset+12,newTotal)){error=L"Cannot update FAT32 MBR partition length.";return false;}
 BYTE boot[512]{};if(!ImageReadAt(g_fat.bpbOffset,boot,512)){error=L"Cannot read FAT32 boot sector for update.";return false;}
 if(!write32(g_fat.bpbOffset+32,newTotal)){error=L"Cannot update FAT32 BPB total-sector count.";return false;}
 const uint16_t backupBoot=Le16(boot+50),fsInfoSector=Le16(boot+48);
 if(backupBoot&&backupBoot<Le16(boot+14)){
  const uint64_t backupOff=FatOffset(backupBoot);
  if(!write32(backupOff+32,newTotal)){error=L"Cannot update backup FAT32 boot sector.";return false;}
 }
 uint32_t freeAfter=static_cast<uint32_t>(freeCount+(target-current));
 auto updateFsInfo=[&](uint64_t off){
  BYTE fs[512]{};if(!ImageReadAt(off,fs,512))return false;
  if(ReadLe32(fs)!=0x41615252u||ReadLe32(fs+484)!=0x61417272u||ReadLe32(fs+508)!=0xAA550000u)return true;
  BYTE q[4]{static_cast<BYTE>(freeAfter),static_cast<BYTE>(freeAfter>>8),static_cast<BYTE>(freeAfter>>16),static_cast<BYTE>(freeAfter>>24)};
  if(!ImageWriteAt(off+488,q,4))return false;
  const uint32_t next=(current+2<=target+1)?current+2:0xFFFFFFFFu;
  q[0]=static_cast<BYTE>(next);q[1]=static_cast<BYTE>(next>>8);q[2]=static_cast<BYTE>(next>>16);q[3]=static_cast<BYTE>(next>>24);
  return ImageWriteAt(off+492,q,4);
 };
 if(fsInfoSector&&fsInfoSector<Le16(boot+14)){
  if(!updateFsInfo(FatOffset(fsInfoSector))){error=L"Cannot update FAT32 FSInfo sector.";return false;}
  if(backupBoot&&backupBoot+fsInfoSector<Le16(boot+14))
   if(!updateFsInfo(FatOffset(backupBoot+fsInfoSector))){error=L"Cannot update backup FAT32 FSInfo sector.";return false;}
 }
 g_fat.total=newTotal;g_fat.partitionSectors=newTotal;
 for(auto& p:g_image.partitions)if(p.firstLba==g_fat.partitionStart&&p.index){p.sectorCount=newTotal;break;}
 UpdateDiskPanels();return true;
}
bool FatEnsureCapacity(std::size_t requiredClusters,std::wstring& error){
 if(!g_fat.mounted||requiredClusters==0)return true;
 const std::uint32_t fatCapacity=static_cast<std::uint32_t>(g_fat.sectorsPerFat)*256u;
 const std::uint32_t maxClusters=(std::min)(65524u,fatCapacity>2?fatCapacity-2:0u);
 const std::uint32_t currentClusters=(g_fat.total-g_fat.dataStart)/g_fat.spc;
 std::size_t freeClusters=0;
 for(std::uint32_t c=2;c<=currentClusters+1;++c)if(FatGet(static_cast<std::uint16_t>(c))==0)++freeClusters;
 if(freeClusters>=requiredClusters)return true;
 if(currentClusters>=maxClusters){error=L"FAT16 volume has reached its maximum supported cluster count.";return false;}
 const std::uint64_t missing=requiredClusters-freeClusters;
 const std::uint64_t targetClusters=(std::min<std::uint64_t>)(maxClusters,
  static_cast<std::uint64_t>(currentClusters)+missing+128u);
 if(targetClusters<static_cast<std::uint64_t>(currentClusters)+missing){
  error=L"FAT16 allocation table cannot describe the requested additional space.";return false;
 }
 const std::uint64_t newTotal64=static_cast<std::uint64_t>(g_fat.dataStart)+targetClusters*g_fat.spc;
 if(newTotal64>0xFFFFFFFFull){error=L"FAT16 volume size exceeds the MBR/BPB limit.";return false;}
 const std::uint32_t newTotal=static_cast<std::uint32_t>(newTotal64);
 const std::uint64_t newEnd=static_cast<std::uint64_t>(g_fat.partitionStart)+newTotal;
 std::uint64_t partitionLimit=0xFFFFFFFFull;
 for(const auto& p:g_image.partitions){
  if(p.firstLba>g_fat.partitionStart)partitionLimit=(std::min<std::uint64_t>)(partitionLimit,p.firstLba);
 }
 if(newEnd>partitionLimit){error=L"Cannot expand FAT16 partition: another partition occupies the following disk area.";return false;}
 const std::uint64_t requiredDiskSectors=(std::max)(g_image.sectorCount,newEnd);
 if(newEnd>g_image.sectorCount && newEnd>partitionLimit){error=L"Not enough contiguous disk space after the FAT16 partition.";return false;}
 if(requiredDiskSectors>g_image.sectorCount){
  const std::uint64_t newFileSize=g_image.dataOffset+requiredDiskSectors*kSectorSize;
  LARGE_INTEGER end{};end.QuadPart=static_cast<LONGLONG>(newFileSize);
  if(!SetFilePointerEx(g_image.file,end,nullptr,FILE_BEGIN)||!SetEndOfFile(g_image.file)){
   error=L"Windows could not extend the disk image file.";return false;
  }
  g_image.fileSize=newFileSize;
  g_image.sectorCount=requiredDiskSectors;
  g_dirty=true;
 }
 BYTE partSize[4]{static_cast<BYTE>(newTotal),static_cast<BYTE>(newTotal>>8),static_cast<BYTE>(newTotal>>16),static_cast<BYTE>(newTotal>>24)};
 if(!ImageWriteAt(g_fat.partitionEntryOffset+12,partSize,4)){error=L"Cannot update the MBR partition size.";return false;}
 BYTE bpbTotal[4]{static_cast<BYTE>(newTotal),static_cast<BYTE>(newTotal>>8),static_cast<BYTE>(newTotal>>16),static_cast<BYTE>(newTotal>>24)};
 BYTE old16[2]{};
 if(!ImageReadAt(g_fat.bpbOffset+19,old16,2)){error=L"Cannot read FAT16 BPB size fields.";return false;}
 if(Le16(old16)!=0){
  if(newTotal>0xFFFFu){BYTE zero[2]{};if(!ImageWriteAt(g_fat.bpbOffset+19,zero,2)||!ImageWriteAt(g_fat.bpbOffset+32,bpbTotal,4)){error=L"Cannot update FAT16 BPB size.";return false;}}
  else {BYTE smallBytes[2]{static_cast<BYTE>(newTotal),static_cast<BYTE>(newTotal>>8)};if(!ImageWriteAt(g_fat.bpbOffset+19,smallBytes,2)){error=L"Cannot update FAT16 BPB size.";return false;}}
 }else if(!ImageWriteAt(g_fat.bpbOffset+32,bpbTotal,4)){error=L"Cannot update FAT16 BPB size.";return false;}
 g_fat.total=newTotal;g_fat.partitionSectors=newTotal;
 for(auto& p:g_image.partitions)if(p.index!=0&&p.firstLba==g_fat.partitionStart&&p.sectorCount!=0){p.sectorCount=newTotal;break;}
 UpdateDiskPanels();
 return true;
}
bool FatAlloc(std::size_t n,std::vector<std::uint16_t>& ch){ch.clear();if(!n)return true;std::uint32_t max=(g_fat.total-g_fat.dataStart)/g_fat.spc+1;for(std::uint32_t c=2;c<=max&&ch.size()<n;++c)if(FatGet((std::uint16_t)c)==0)ch.push_back((std::uint16_t)c);if(ch.size()!=n){ch.clear();return false;}for(std::size_t i=0;i<ch.size();++i)if(!FatSet(ch[i],i+1<ch.size()?ch[i+1]:0xFFFF))return false;return true;}
bool FatShort(const std::wstring& name,BYTE out[11]){
 std::fill(out,out+11,' ');auto d=name.find_last_of(L'.');auto b=name.substr(0,d),e=d==std::wstring::npos?L"":name.substr(d+1);
 if(b.empty()||b.size()>8||e.size()>3)return false;
 auto ok=[](wchar_t c){return c>=33&&c<=126&&c!=L'"'&&c!=L'*'&&c!=L'+'&&c!=L','&&c!=L'/'&&c!=L':'&&c!=L';'&&c!=L'<'&&c!=L'='&&c!=L'>'&&c!=L'?'&&c!=L'['&&c!=L'\\'&&c!=L']'&&c!=L'|';};
 for(size_t i=0;i<b.size();++i){if(!ok(b[i]))return false;out[i]=static_cast<BYTE>(towupper(b[i]));}
 for(size_t i=0;i<e.size();++i){if(!ok(e[i]))return false;out[8+i]=static_cast<BYTE>(towupper(e[i]));}return true;
}
bool FatMakeShortAlias(const std::wstring& name,BYTE out[11]){
 BYTE q[11]{};if(FatShort(name,q)){bool used=false;for(const auto& it:g_fat.items)if(!memcmp(it.shortName.data(),q,11)){used=true;break;}if(!used){memcpy(out,q,11);return true;}}
 std::wstring base,ext;auto dot=name.find_last_of(L'.');
 for(wchar_t c:name.substr(0,dot))if(iswalnum(c)&&c<128)base.push_back(static_cast<wchar_t>(towupper(c)));
 if(dot!=std::wstring::npos)for(wchar_t c:name.substr(dot+1))if(iswalnum(c)&&c<128)ext.push_back(static_cast<wchar_t>(towupper(c)));
 if(base.empty())base=L"FILE";if(ext.size()>3)ext.resize(3);
 for(unsigned n=1;n<1000000;++n){auto tail=L"~"+std::to_wstring(n);size_t keep=8-tail.size();std::fill(out,out+11,' ');
  for(size_t i=0;i<(std::min)(keep,base.size());++i)out[i]=static_cast<BYTE>(base[i]);memcpy(out+keep,tail.data(),tail.size());
  for(size_t i=0;i<ext.size();++i)out[8+i]=static_cast<BYTE>(ext[i]);
  bool used=false;for(const auto& it:g_fat.items)if(!memcmp(it.shortName.data(),out,11)){used=true;break;}if(!used)return true;
 }return false;
}
std::vector<std::array<BYTE,32>> FatBuildEntries(const std::wstring& name,const BYTE sn[11],const BYTE shortEntry[32]){
 std::vector<std::array<BYTE,32>> out;BYTE q[11]{};
 if(FatShort(name,q)&&!memcmp(q,sn,11)){std::array<BYTE,32> e{};memcpy(e.data(),shortEntry,32);out.push_back(e);return out;}
 if(name.size()>255)return out;const size_t count=(name.size()+1+12)/13;const BYTE sum=FatLfnChecksum(sn);
 static const unsigned at[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
 for(size_t ord=count;ord>=1;--ord){std::array<BYTE,32> e{};e.fill(0xFF);e[0]=static_cast<BYTE>(ord|(ord==count?0x40:0));e[11]=0x0F;e[12]=0;e[13]=sum;e[26]=e[27]=0;
  for(unsigned j=0;j<13;++j){size_t k=(ord-1)*13+j;wchar_t c=k<name.size()?name[k]:(k==name.size()?0:0xFFFF);e[at[j]]=static_cast<BYTE>(c);e[at[j]+1]=static_cast<BYTE>(c>>8);}
  out.push_back(e);
 }
 std::array<BYTE,32> se{};memcpy(se.data(),shortEntry,32);out.push_back(se);return out;
}
bool FatAddEntries(const std::vector<std::array<BYTE,32>>& entries,std::wstring& error){
 std::vector<std::uint64_t> slots;const bool fixedRoot=g_fat.root&&!g_fat.fat32;
 if(fixedRoot){for(std::uint32_t i=0;i<g_fat.rootSectors*16;++i)slots.push_back(FatOffset(g_fat.rootStart)+(std::uint64_t)i*32);}
 else{
  const auto first=g_fat.root?g_fat.rootCluster:g_fat.current;std::vector<std::uint32_t> chain;
  if(!FatChain(first,chain)){error=L"Cannot read current directory chain.";return false;}
  const size_t cb=static_cast<size_t>(g_fat.spc)*512;
  for(auto c:chain){auto off=FatOffset(g_fat.dataStart+(c-2)*g_fat.spc);for(size_t j=0;j<cb/32;++j)slots.push_back(off+j*32);}
 }
 auto findRun=[&]()->size_t{BYTE e[32];size_t run=0;for(size_t i=0;i<slots.size();++i){if(!ImageReadAt(slots[i],e,32))return SIZE_MAX;if(e[0]==0||e[0]==0xE5)++run;else run=0;if(run>=entries.size())return i+1-run;}return SIZE_MAX;};
 size_t start=findRun();
 if(start==SIZE_MAX&&!fixedRoot){
  const auto first=g_fat.root?g_fat.rootCluster:g_fat.current;std::vector<std::uint32_t> chain;
  if(!FatChain(first,chain)){error=L"Cannot read directory chain.";return false;}
  const size_t cb=static_cast<size_t>(g_fat.spc)*512,per=cb/32;
  const size_t add=(entries.size()+per-1)/per;std::vector<std::uint32_t> extra;
  if(g_fat.fat32){if(!FatEnsureCapacity32(add,error))return false;if(!FatAlloc32(add,extra)){error=L"No free clusters to extend directory.";return false;}}
  else{std::vector<std::uint16_t> q;if(!FatAlloc(add,q)){error=L"No free clusters to extend directory.";return false;}extra.assign(q.begin(),q.end());}
  bool linked=g_fat.fat32?FatSet32(chain.back(),extra.front()):FatSet(static_cast<std::uint16_t>(chain.back()),static_cast<std::uint16_t>(extra.front()));
  if(!linked){error=L"Cannot link extended directory.";return false;}
  std::vector<BYTE> zero(cb,0);
  for(auto c:extra){auto off=FatOffset(g_fat.dataStart+(c-2)*g_fat.spc);if(!ImageWriteAt(off,zero.data(),static_cast<DWORD>(cb))){error=L"Cannot initialize directory extension.";return false;}for(size_t j=0;j<per;++j)slots.push_back(off+j*32);}
  start=findRun();
 }
 if(start==SIZE_MAX){error=fixedRoot?L"FAT16 fixed root directory is full.":L"No contiguous directory entry range available.";return false;}
 for(size_t j=0;j<entries.size();++j)if(!ImageWriteAt(slots[start+j],entries[j].data(),32)){error=L"Directory entry write failed.";return false;}
 return true;
}
bool FatFreeChain(const FatItem& item,std::wstring& error){
 if(item.cluster>=2){std::vector<std::uint32_t> chain;if(!FatChain(item.cluster,chain)){error=L"Cannot read existing file cluster chain.";return false;}
  for(auto c:chain){const bool ok=g_fat.fat32?FatSet32(c,0):FatSet(static_cast<std::uint16_t>(c),0);if(!ok){error=L"Cannot release existing file clusters.";return false;}}}
 for(auto off:item.entryOffsets){BYTE deleted=0xE5;if(!ImageWriteAt(off,&deleted,1)){error=L"Cannot remove old directory entries.";return false;}}
 return true;
}
bool FatImportFile(const std::wstring& path,std::wstring& error,bool replaceExisting=false){
 HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f==INVALID_HANDLE_VALUE){error=L"Cannot open: "+path;return false;}
 LARGE_INTEGER z{};if(!GetFileSizeEx(f,&z)||z.QuadPart<0||z.QuadPart>0xFFFFFFFFll){CloseHandle(f);error=L"File exceeds the FAT 32-bit file-size limit.";return false;}
 const std::wstring name=FileNameOnly(path);if(name.empty()||name.size()>255){CloseHandle(f);error=L"VFAT filename must contain 1..255 UTF-16 characters.";return false;}
 const auto existing=std::find_if(g_fat.items.begin(),g_fat.items.end(),[&](const FatItem& it){return _wcsicmp(it.name.c_str(),name.c_str())==0;});
 if(existing!=g_fat.items.end()&&(!replaceExisting||existing->dir)){CloseHandle(f);error=existing->dir?L"A directory already has this name: "+name:L"Name already exists: "+name;return false;}
 BYTE sn[11];if(existing!=g_fat.items.end())memcpy(sn,existing->shortName.data(),11);else if(!FatMakeShortAlias(name,sn)){CloseHandle(f);error=L"Cannot generate a unique FAT short-name alias.";return false;}
 std::vector<BYTE> data;try{data.resize(static_cast<size_t>(z.QuadPart));}catch(...){CloseHandle(f);error=L"Not enough memory to stage this file.";return false;}
 size_t pos=0;while(pos<data.size()){DWORD got=0,ask=static_cast<DWORD>((std::min)(data.size()-pos,static_cast<size_t>(1<<20)));if(!ReadFile(f,data.data()+pos,ask,&got,nullptr)||!got){CloseHandle(f);error=L"Read error: "+name;return false;}pos+=got;}CloseHandle(f);
 if(existing!=g_fat.items.end()&&!FatFreeChain(*existing,error))return false;
 const size_t cb=static_cast<size_t>(g_fat.spc)*512,need=data.empty()?0:(data.size()+cb-1)/cb;
 std::vector<uint32_t> chain;
 if(g_fat.fat32){if(!FatEnsureCapacity32(need,error))return false;if(!FatAlloc32(need,chain)){error=L"Not enough free FAT32 clusters.";return false;}}
 else{std::wstring e;if(!FatEnsureCapacity(need,e)){error=e;return false;}std::vector<uint16_t> q;if(!FatAlloc(need,q)){error=L"Not enough free FAT16 clusters.";return false;}chain.assign(q.begin(),q.end());}
 std::vector<BYTE> block(cb);pos=0;
 for(auto c:chain){std::fill(block.begin(),block.end(),0);size_t n=(std::min)(cb,data.size()-pos);if(n)memcpy(block.data(),data.data()+pos,n);
  const uint32_t sec=g_fat.dataStart+(c-2)*g_fat.spc;if(!ImageWriteAt(FatOffset(sec),block.data(),static_cast<DWORD>(cb))){error=L"File data write failed.";return false;}pos+=n;}
 BYTE e[32]{};memcpy(e,sn,11);e[11]=0x20;const uint32_t first=chain.empty()?0:chain.front();
 e[26]=static_cast<BYTE>(first);e[27]=static_cast<BYTE>(first>>8);if(g_fat.fat32){e[20]=static_cast<BYTE>(first>>16);e[21]=static_cast<BYTE>(first>>24);}
 const uint32_t len=static_cast<uint32_t>(data.size());e[28]=static_cast<BYTE>(len);e[29]=static_cast<BYTE>(len>>8);e[30]=static_cast<BYTE>(len>>16);e[31]=static_cast<BYTE>(len>>24);
 auto entries=FatBuildEntries(name,sn,e);if(entries.empty()||!FatAddEntries(entries,error))return false;
 return FatReadDir(g_fat.root,g_fat.current);
}
bool FatCreateDirectory(const std::wstring& name,uint32_t& newCluster,std::wstring& error){
 if(name.empty()||name.size()>255){error=L"Directory name must contain 1..255 UTF-16 characters.";return false;}
 for(const auto& it:g_fat.items)if(_wcsicmp(it.name.c_str(),name.c_str())==0){error=L"Name already exists: "+name;return false;}
 BYTE sn[11];if(!FatMakeShortAlias(name,sn)){error=L"Cannot generate a unique directory alias.";return false;}
 std::vector<uint32_t> allocated;
 if(g_fat.fat32){if(!FatEnsureCapacity32(1,error))return false;if(!FatAlloc32(1,allocated)){error=L"No free cluster for new directory.";return false;}}
 else{std::vector<uint16_t> q;if(!FatAlloc(1,q)){error=L"No free cluster for new directory.";return false;}allocated.push_back(q[0]);}
 newCluster=allocated[0];const size_t cb=static_cast<size_t>(g_fat.spc)*512;std::vector<BYTE> data(cb,0);
 const uint32_t parent=g_fat.root?(g_fat.fat32?g_fat.rootCluster:0):g_fat.current;
 auto dot=[&](BYTE* e,bool isParent,uint32_t cl){memset(e,' ',11);e[0]='.';if(isParent)e[1]='.';e[11]=0x10;e[26]=static_cast<BYTE>(cl);e[27]=static_cast<BYTE>(cl>>8);if(g_fat.fat32){e[20]=static_cast<BYTE>(cl>>16);e[21]=static_cast<BYTE>(cl>>24);}};
 dot(data.data(),false,newCluster);dot(data.data()+32,true,parent);
 if(!ImageWriteAt(FatOffset(g_fat.dataStart+(newCluster-2)*g_fat.spc),data.data(),static_cast<DWORD>(cb))){error=L"Cannot initialize new directory.";return false;}
 BYTE e[32]{};memcpy(e,sn,11);e[11]=0x10;e[26]=static_cast<BYTE>(newCluster);e[27]=static_cast<BYTE>(newCluster>>8);if(g_fat.fat32){e[20]=static_cast<BYTE>(newCluster>>16);e[21]=static_cast<BYTE>(newCluster>>24);}
 auto entries=FatBuildEntries(name,sn,e);if(entries.empty()||!FatAddEntries(entries,error))return false;
 return FatReadDir(g_fat.root,g_fat.current);
}
bool FatImportPath(const std::wstring& path,std::wstring& error,bool replaceExisting);
bool FatUpdateFsInfo(std::wstring& error);
bool FatImportTransactional(const std::wstring& path,std::wstring& error,bool replaceExisting=false){
 const auto overlayBefore=g_overlay;const bool dirtyBefore=g_dirty;const uint64_t sizeBefore=g_image.fileSize,sectorsBefore=g_image.sectorCount;
 const auto fatBefore=g_fat;const auto partsBefore=g_image.partitions;
 auto rollback=[&](){
  g_overlay=overlayBefore;g_dirty=dirtyBefore;g_fat=fatBefore;g_image.partitions=partsBefore;
  if(g_image.fileSize>sizeBefore){LARGE_INTEGER end{};end.QuadPart=static_cast<LONGLONG>(sizeBefore);SetFilePointerEx(g_image.file,end,nullptr,FILE_BEGIN);SetEndOfFile(g_image.file);}
  g_image.fileSize=sizeBefore;g_image.sectorCount=sectorsBefore;UpdateDiskPanels();
 };
 if(!FatImportPath(path,error,replaceExisting)){rollback();return false;}
 if(!FatUpdateFsInfo(error)){rollback();return false;}
 return true;
}
bool FatImportPath(const std::wstring& path,std::wstring& error,bool replaceExisting){
 const DWORD attr=GetFileAttributesW(path.c_str());if(attr==INVALID_FILE_ATTRIBUTES){error=L"Cannot access: "+path;return false;}
 if(!(attr&FILE_ATTRIBUTE_DIRECTORY))return FatImportFile(path,error,replaceExisting);
 const std::wstring name=FileNameOnly(path);uint32_t cluster=0;if(!FatCreateDirectory(name,cluster,error))return false;
 const bool parentRoot=g_fat.root;const uint32_t parentCurrent=g_fat.current;const std::wstring parentPath=g_fat.path;
 if(!FatReadDir(false,cluster)){error=L"Cannot open newly created directory: "+name;return false;}
 g_fat.path+=(g_fat.path==L"\\"?L"":L"\\")+name;
 WIN32_FIND_DATAW fd{};HANDLE h=FindFirstFileW((path+L"\\*").c_str(),&fd);
 if(h==INVALID_HANDLE_VALUE){error=L"Cannot enumerate directory: "+path;FatReadDir(parentRoot,parentCurrent);g_fat.path=parentPath;return false;}
 bool ok=true;do{if(!wcscmp(fd.cFileName,L".")||!wcscmp(fd.cFileName,L".."))continue;
  if(!FatImportPath(path+L"\\"+fd.cFileName,error,false)){ok=false;break;}
 }while(FindNextFileW(h,&fd));FindClose(h);
 if(!FatReadDir(parentRoot,parentCurrent)){error=L"Cannot return to parent directory.";return false;}g_fat.path=parentPath;return ok;
}
bool FatReadFile(const FatItem& it,std::vector<BYTE>& data){data.clear();if(!it.size)return true;std::vector<std::uint32_t> ch;if(!FatChain(it.cluster,ch))return false;size_t cb=(size_t)g_fat.spc*512;if(ch.size()*cb<it.size)return false;data.resize(it.size);size_t pos=0;for(auto c:ch){if(pos>=data.size())break;size_t n=(std::min)(cb,data.size()-pos);auto sec=g_fat.dataStart+(c-2)*g_fat.spc;if(!ImageReadAt(FatOffset(sec),data.data()+pos,(DWORD)n))return false;pos+=n;}return pos==data.size();}
bool FatExportToTemp(const FatItem& it,std::wstring& path,std::wstring& error){std::vector<BYTE>d;if(!FatReadFile(it,d)){error=L"Cannot read FAT16/FAT32 file.";return false;}wchar_t t[MAX_PATH]{};if(!GetTempPathW(MAX_PATH,t)){error=L"Cannot locate temp folder.";return false;}std::wstring dir=std::wstring(t)+L"Project139-DnD";CreateDirectoryW(dir.c_str(),nullptr);path=dir+L"\\"+it.name;HANDLE f=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY,nullptr);if(f==INVALID_HANDLE_VALUE){error=L"Cannot create temporary file.";return false;}size_t p=0;while(p<d.size()){DWORD n=0,a=(DWORD)(std::min)(d.size()-p,(size_t)(1<<20));if(!WriteFile(f,d.data()+p,a,&n,nullptr)||!n){CloseHandle(f);error=L"Temporary file write failed.";return false;}p+=n;}CloseHandle(f);return true;}
class DragSrc:public IDropSource{LONG refs=1;public:HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void**p)override{if(!p)return E_POINTER;*p=nullptr;if(i==IID_IUnknown||i==IID_IDropSource){*p=this;AddRef();return S_OK;}return E_NOINTERFACE;}ULONG STDMETHODCALLTYPE AddRef()override{return InterlockedIncrement(&refs);}ULONG STDMETHODCALLTYPE Release()override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc,DWORD k)override{if(esc)return DRAGDROP_S_CANCEL;return(k&MK_LBUTTON)?S_OK:DRAGDROP_S_DROP;}HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD)override{return DRAGDROP_S_USEDEFAULTCURSORS;}};
class DropTarget:public IDropTarget{LONG refs=1;HWND owner;public:DropTarget(HWND h):owner(h){}HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void**p)override{if(!p)return E_POINTER;*p=nullptr;if(i==IID_IUnknown||i==IID_IDropTarget){*p=this;AddRef();return S_OK;}return E_NOINTERFACE;}ULONG STDMETHODCALLTYPE AddRef()override{return InterlockedIncrement(&refs);}ULONG STDMETHODCALLTYPE Release()override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}HRESULT STDMETHODCALLTYPE DragEnter(IDataObject*d,DWORD,POINTL,DWORD*e)override{FORMATETC f{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};*e=(g_fat.mounted&&d&&SUCCEEDED(d->QueryGetData(&f)))?DROPEFFECT_COPY:DROPEFFECT_NONE;return S_OK;}HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL,DWORD*e)override{*e=g_fat.mounted?DROPEFFECT_COPY:DROPEFFECT_NONE;return S_OK;}HRESULT STDMETHODCALLTYPE DragLeave()override{return S_OK;}HRESULT STDMETHODCALLTYPE Drop(IDataObject*d,DWORD,POINTL,DWORD*e)override{*e=DROPEFFECT_NONE;FORMATETC f{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};STGMEDIUM m{};if(!d||FAILED(d->GetData(&f,&m)))return E_FAIL;HDROP h=(HDROP)m.hGlobal;UINT count=DragQueryFileW(h,0xFFFFFFFF,nullptr,0),ok=0;std::wstring errors;for(UINT i=0;i<count;++i){UINT n=DragQueryFileW(h,i,nullptr,0);std::wstring p(n+1,L'\0');DragQueryFileW(h,i,p.data(),n+1);p.resize(n);DWORD a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES){errors+=L"Cannot access: "+p+L"\r\n";continue;}std::wstring err;bool replace=false;const std::wstring incoming=FileNameOnly(p);auto collision=std::find_if(g_fat.items.begin(),g_fat.items.end(),[&](const FatItem& item){return _wcsicmp(item.name.c_str(),incoming.c_str())==0;});if(collision!=g_fat.items.end()){if(collision->dir){errors+=L"A directory already has this name: "+incoming+L"\r\n";continue;}const int answer=MessageBoxW(owner,(L"File \""+incoming+L"\" already exists on the disk image.\r\nReplace it?").c_str(),kWindowTitle,MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2);if(answer!=IDYES)continue;replace=true;}if(FatImportTransactional(p,err,replace))++ok;else errors+=err+L"\r\n";}ReleaseStgMedium(&m);FatReadDir(g_fat.root,g_fat.current);FatRefresh();SetPanelText(g_statusBar,L"Imported "+std::to_wstring(ok)+L" file(s)"+(g_dirty?L" - unsaved":L""));if(!errors.empty())MessageBoxW(owner,errors.c_str(),kWindowTitle,MB_OK|MB_ICONWARNING);if(ok)*e=DROPEFFECT_COPY;return S_OK;}};
DropTarget* g_target=nullptr;
LRESULT CALLBACK ListSubclass(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR){if(m==WM_LBUTTONDOWN){g_dragStart={GET_X_LPARAM(l),GET_Y_LPARAM(l)};LRESULT q=SendMessageW(h,LB_ITEMFROMPOINT,0,l);g_dragIndex=HIWORD(q)?LB_ERR:LOWORD(q);g_dragStarted=false;}if(m==WM_MOUSEMOVE&&(w&MK_LBUTTON)&&!g_dragStarted&&g_dragIndex>=0&&g_fat.mounted){POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};if(abs(p.x-g_dragStart.x)>GetSystemMetrics(SM_CXDRAG)||abs(p.y-g_dragStart.y)>GetSystemMetrics(SM_CYDRAG)){wchar_t line[1024]{};SendMessageW(h,LB_GETTEXT,g_dragIndex,(LPARAM)line);std::wstring t(line);if(t.rfind(L"[FILE] ",0)==0){std::wstring name=t.substr(7);auto q=name.find(L"   (");if(q!=std::wstring::npos)name.resize(q);auto it=std::find_if(g_fat.items.begin(),g_fat.items.end(),[&](const FatItem&x){return!x.dir&&x.name==name;});if(it!=g_fat.items.end()){std::wstring temp,err;if(FatExportToTemp(*it,temp,err)){PIDLIST_ABSOLUTE pidl=nullptr;if(SUCCEEDED(SHParseDisplayName(temp.c_str(),nullptr,&pidl,0,nullptr))){PCUITEMID_CHILD arr[1]{(PCUITEMID_CHILD)pidl};IDataObject*data=nullptr;if(SUCCEEDED(SHCreateDataObject(nullptr,1,arr,nullptr,IID_IDataObject,(void**)&data))){DragSrc*src=new DragSrc;DWORD effect=0;DoDragDrop(data,src,DROPEFFECT_COPY,&effect);src->Release();data->Release();}CoTaskMemFree(pidl);}}else MessageBoxW(GetParent(h),err.c_str(),kWindowTitle,MB_OK|MB_ICONERROR);}}g_dragStarted=true;}}if(m==WM_LBUTTONUP){g_dragIndex=LB_ERR;g_dragStarted=false;}return DefSubclassProc(h,m,w,l);}

void CloseImage()
{
    if(g_image.IsOpen() && g_dirty && g_image.fileSize>g_image.originalFileSize){
        LARGE_INTEGER end{};end.QuadPart=static_cast<LONGLONG>(g_image.originalFileSize);
        SetFilePointerEx(g_image.file,end,nullptr,FILE_BEGIN);
        SetEndOfFile(g_image.file);
    }
    if (g_image.IsOpen())
        CloseHandle(g_image.file);
    g_image = DiskImage{};
    g_fat = FatState{};
    g_overlay.clear(); g_dirty=false;
    if (g_contentsList) SendMessageW(g_contentsList, LB_RESETCONTENT, 0, 0);
    UpdateImageUi();
}

bool LoadImage(const std::wstring& path, std::wstring& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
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

    std::uint64_t mbrOffset=0;
    BYTE mbr[kSectorSize]{};
    bool foundMbr=false;
    const std::uint64_t scanBytes=isRsIde?(std::min)(fileSize,kRsIdeScanLimit+kSectorSize):kSectorSize;
    std::vector<BYTE> scan(static_cast<std::size_t>(scanBytes));
    if(!ReadAt(file,0,scan.data(),static_cast<DWORD>(scan.size()))) { error=L"Cannot read the image header and MBR search area."; CloseHandle(file); return false; }
    const std::uint64_t lastOffset=isRsIde?(std::min)(fileSize,kRsIdeScanLimit):0;
    for(std::uint64_t off=0;off<=lastOffset && off+kSectorSize<=scan.size();++off) {
        const BYTE* ebr=scan.data()+off;
        if(ebr[510]!=0x55 || ebr[511]!=0xAA) continue;
        const std::uint64_t sectors=(fileSize-off)/kSectorSize;
        unsigned valid=0, fat=0;
        for(unsigned i=0;i<4;++i) {
            const BYTE* e=ebr+446+i*16; const BYTE boot=e[0], type=e[4];
            const std::uint32_t first=ReadLe32(e+8), count=ReadLe32(e+12);
            if((boot==0||boot==0x80)&&type&&count&&first<sectors&&static_cast<std::uint64_t>(first)+count<=sectors) {
                ++valid; if(type==0x04||type==0x06||type==0x0B||type==0x0C||type==0x0E) ++fat;
            }
        }
        if(valid && (fat||!isRsIde)) { mbrOffset=off; memcpy(mbr,ebr,sizeof(mbr)); foundMbr=true; if(!isRsIde||fat) break; }
    }
    if(!foundMbr) { error=isRsIde?L"No valid MBR was found in the first 64 KiB of the RS-IDE container.":L"No valid MBR signature at image offset 0."; CloseHandle(file); return false; }
    const std::uint64_t dataOffset=mbrOffset;
    const std::uint64_t sectorCount=(fileSize-dataOffset)/kSectorSize;

    DiskImage candidate;
    candidate.file = file;
    candidate.path = path;
    candidate.format = isRsIde ? L"RS-IDE container" : L"RAW image";
    candidate.fileSize = fileSize;
    candidate.originalFileSize = fileSize;
    candidate.dataOffset = dataOffset;
    candidate.mbrOffset = mbrOffset;
    candidate.sectorCount = sectorCount;
    candidate.hasMbr = true;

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

    if(g_dirty && MessageBoxW(g_contentsList,L"Discard unsaved changes and open another image?",kWindowTitle,MB_YESNO|MB_ICONWARNING)!=IDYES) { CloseHandle(file); return false; }
    CloseImage();
    g_image = std::move(candidate);
    g_overlay.clear(); g_dirty=false;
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



enum class CreateFs { Fat16, Fat32 };
enum class CreateFormat { Hdf, Img, Raw };

struct CreateDialogState {
    HWND window=nullptr;
    HWND sizeEdit=nullptr;
    HWND fsCombo=nullptr;
    HWND formatCombo=nullptr;
    bool accepted=false;
    std::uint64_t sizeMiB=256;
    CreateFs fs=CreateFs::Fat32;
    CreateFormat format=CreateFormat::Img;
};

constexpr wchar_t kCreateDialogClass[] = L"Project139CreateImageDialog";
constexpr int IDC_CREATE_SIZE=3101, IDC_CREATE_FS=3102, IDC_CREATE_FORMAT=3103;
constexpr int IDC_CREATE_OK=3104, IDC_CREATE_CANCEL=3105;

LRESULT CALLBACK CreateDialogProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* s=reinterpret_cast<CreateDialogState*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        auto* cs=reinterpret_cast<CREATESTRUCTW*>(lp);
        s=static_cast<CreateDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
        s->window=w;
    }
    if(!s) return DefWindowProcW(w,msg,wp,lp);
    switch(msg) {
    case WM_CREATE: {
        const HINSTANCE hi=GetModuleHandleW(nullptr);
        auto label=[&](const wchar_t* t,int y){CreateWindowExW(0,L"STATIC",t,WS_CHILD|WS_VISIBLE,18,y,125,22,w,nullptr,hi,nullptr);};
        label(L"Image size (MiB):",22);
        s->sizeEdit=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"256",WS_CHILD|WS_VISIBLE|ES_AUTOHSCROLL|ES_NUMBER,150,19,190,25,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CREATE_SIZE)),hi,nullptr);
        label(L"File system:",62);
        s->fsCombo=CreateWindowExW(0,L"COMBOBOX",nullptr,WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST|WS_VSCROLL,150,59,190,120,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CREATE_FS)),hi,nullptr);
        SendMessageW(s->fsCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"FAT16"));
        SendMessageW(s->fsCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"FAT32"));
        SendMessageW(s->fsCombo,CB_SETCURSEL,1,0);
        label(L"Image format:",102);
        s->formatCombo=CreateWindowExW(0,L"COMBOBOX",nullptr,WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST|WS_VSCROLL,150,99,190,120,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CREATE_FORMAT)),hi,nullptr);
        SendMessageW(s->formatCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"RS-IDE HDF 1.1"));
        SendMessageW(s->formatCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"IMG (RAW sectors)"));
        SendMessageW(s->formatCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"RAW (RAW sectors)"));
        SendMessageW(s->formatCombo,CB_SETCURSEL,1,0);
        CreateWindowExW(0,L"BUTTON",L"Create",WS_CHILD|WS_VISIBLE|BS_DEFPUSHBUTTON,150,151,90,29,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CREATE_OK)),hi,nullptr);
        CreateWindowExW(0,L"BUTTON",L"Cancel",WS_CHILD|WS_VISIBLE,250,151,90,29,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CREATE_CANCEL)),hi,nullptr);
        return 0;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==IDC_CREATE_OK) {
            wchar_t value[32]{}; GetWindowTextW(s->sizeEdit,value,32);
            wchar_t* end=nullptr; unsigned long long n=wcstoull(value,&end,10);
            if(value[0]==0||!end||*end||n<16||n>2048) {
                MessageBoxW(w,L"Enter a size from 16 to 2048 MiB.",kWindowTitle,MB_OK|MB_ICONWARNING);
                return 0;
            }
            s->sizeMiB=n;
            s->fs=SendMessageW(s->fsCombo,CB_GETCURSEL,0,0)==0?CreateFs::Fat16:CreateFs::Fat32;
            const LRESULT f=SendMessageW(s->formatCombo,CB_GETCURSEL,0,0);
            s->format=f==0?CreateFormat::Hdf:(f==2?CreateFormat::Raw:CreateFormat::Img);
            s->accepted=true; DestroyWindow(w); return 0;
        }
        if(LOWORD(wp)==IDC_CREATE_CANCEL) { DestroyWindow(w); return 0; }
        break;
    case WM_CLOSE: DestroyWindow(w); return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

bool ShowCreateImageOptions(HWND owner, CreateDialogState& state)
{
    static bool registered=false;
    if(!registered) {
        WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=CreateDialogProc; wc.lpszClassName=kCreateDialogClass;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);
        if(!RegisterClassExW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        registered=true;
    }
    RECT r{}; GetWindowRect(owner,&r);
    HWND w=CreateWindowExW(WS_EX_DLGMODALFRAME|WS_EX_CONTROLPARENT,kCreateDialogClass,
        L"Create disk image",WS_CAPTION|WS_SYSMENU|WS_POPUP,
        r.left+(r.right-r.left-370)/2,r.top+(r.bottom-r.top-235)/2,370,235,
        owner,nullptr,GetModuleHandleW(nullptr),&state);
    if(!w) return false;
    EnableWindow(owner,FALSE); ShowWindow(w,SW_SHOW); UpdateWindow(w);
    MSG msg{};
    while(IsWindow(w)&&GetMessageW(&msg,nullptr,0,0)>0) {
        if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    EnableWindow(owner,TRUE); SetForegroundWindow(owner);
    return state.accepted;
}

static void PutLe16(BYTE* p,std::uint16_t v){p[0]=static_cast<BYTE>(v);p[1]=static_cast<BYTE>(v>>8);}
static void PutLe32(BYTE* p,std::uint32_t v){p[0]=static_cast<BYTE>(v);p[1]=static_cast<BYTE>(v>>8);p[2]=static_cast<BYTE>(v>>16);p[3]=static_cast<BYTE>(v>>24);}

bool CreateFatImageData(HANDLE file,std::uint64_t imageBytes,std::uint64_t baseOffset,CreateFs fs,std::wstring& error)
{
    const std::uint32_t imageSectors=static_cast<std::uint32_t>(imageBytes/512);
    constexpr std::uint32_t partitionStart=2048, fatCount=2;
    const bool fat32=fs==CreateFs::Fat32;
    const std::uint32_t reserved=fat32?32:1;
    const std::uint32_t rootEntries=fat32?0:512;
    const std::uint32_t rootSectors=fat32?0:(rootEntries*32+511)/512;
    std::uint32_t spc=1, fatSectors=1, clusters=0, dataStart=0, volumeSectors=imageSectors-partitionStart;
    bool valid=false;
    for(;spc<=128;spc*=2) {
        fatSectors=1;
        for(unsigned pass=0;pass<32;++pass) {
            const std::uint64_t overhead=static_cast<std::uint64_t>(reserved)+rootSectors+fatCount*fatSectors;
            if(overhead>=volumeSectors) break;
            clusters=static_cast<std::uint32_t>((volumeSectors-overhead)/spc);
            const std::uint32_t need=static_cast<std::uint32_t>((static_cast<std::uint64_t>(clusters+2)*(fat32?4:2)+511)/512);
            if(need==fatSectors) break;
            fatSectors=need;
        }
        dataStart=reserved+fatCount*fatSectors+rootSectors;
        clusters=(volumeSectors-dataStart)/spc;
        if(fat32 ? (clusters>=65525 && clusters<=0x0FFFFFF5u) : (clusters>=4085 && clusters<65525)) {valid=true;break;}
    }
    if(!valid){error=fat32?L"Selected size is too small or too large for a valid FAT32 volume.":L"Selected size cannot be represented as FAT16 (valid cluster count is 4085..65524).";return false;}
    if(static_cast<std::uint64_t>(fatSectors)*512/(fat32?4:2)<static_cast<std::uint64_t>(clusters)+2){error=L"Internal FAT sizing error.";return false;}

    auto writeAt=[&](std::uint64_t off,const BYTE* data,DWORD bytes){
        LARGE_INTEGER p{};p.QuadPart=static_cast<LONGLONG>(baseOffset+off);
        if(!SetFilePointerEx(file,p,nullptr,FILE_BEGIN))return false;
        DWORD n=0;return WriteFile(file,data,bytes,&n,nullptr)&&n==bytes;
    };
    BYTE mbr[512]{};
    mbr[446]=0; mbr[450]=fat32?0x0C:0x0E;
    std::fill(mbr+447,mbr+450,0xFF); std::fill(mbr+451,mbr+454,0xFF);
    PutLe32(mbr+454,partitionStart); PutLe32(mbr+458,volumeSectors);
    PutLe32(mbr+440,GetTickCount()); mbr[510]=0x55;mbr[511]=0xAA;
    if(!writeAt(0,mbr,512)){error=L"Cannot write MBR.";return false;}

    BYTE boot[512]{};
    boot[0]=0xEB;boot[1]=fat32?0x58:0x3C;boot[2]=0x90;memcpy(boot+3,"MSWIN4.1",8);
    PutLe16(boot+11,512);boot[13]=static_cast<BYTE>(spc);PutLe16(boot+14,static_cast<std::uint16_t>(reserved));
    boot[16]=2;PutLe16(boot+17,static_cast<std::uint16_t>(rootEntries));boot[21]=0xF8;
    PutLe16(boot+24,63);PutLe16(boot+26,255);PutLe32(boot+28,partitionStart);
    if(fat32) {
        PutLe32(boot+32,volumeSectors);PutLe32(boot+36,fatSectors);
        PutLe16(boot+40,0);PutLe16(boot+42,0);PutLe32(boot+44,2);
        PutLe16(boot+48,1);PutLe16(boot+50,6);boot[64]=0x80;boot[66]=0x29;
        const std::uint32_t id=GetTickCount()^imageSectors;PutLe32(boot+67,id);
        memcpy(boot+71,"NO NAME    ",11);memcpy(boot+82,"FAT32   ",8);
    } else {
        if(volumeSectors<=65535)PutLe16(boot+19,static_cast<std::uint16_t>(volumeSectors));else PutLe32(boot+32,volumeSectors);
        PutLe16(boot+22,static_cast<std::uint16_t>(fatSectors));boot[36]=0x80;boot[38]=0x29;
        const std::uint32_t id=GetTickCount()^imageSectors;PutLe32(boot+39,id);
        memcpy(boot+43,"NO NAME    ",11);memcpy(boot+54,"FAT16   ",8);
    }
    boot[510]=0x55;boot[511]=0xAA;
    const std::uint64_t vo=static_cast<std::uint64_t>(partitionStart)*512;
    if(!writeAt(vo,boot,512)){error=L"Cannot write volume boot sector.";return false;}
    if(fat32) {
        if(!writeAt(vo+6ull*512,boot,512)){error=L"Cannot write backup boot sector.";return false;}
        BYTE fsinfo[512]{};PutLe32(fsinfo,0x41615252);PutLe32(fsinfo+484,0x61417272);
        PutLe32(fsinfo+488,clusters-1);PutLe32(fsinfo+492,3);PutLe32(fsinfo+508,0xAA550000);
        if(!writeAt(vo+512,fsinfo,512)||!writeAt(vo+7ull*512,fsinfo,512)){error=L"Cannot write FAT32 FSInfo.";return false;}
    }
    BYTE firstFat[512]{};
    if(fat32){PutLe32(firstFat,0x0FFFFFF8);PutLe32(firstFat+4,0x0FFFFFFF);PutLe32(firstFat+8,0x0FFFFFFF);}
    else {PutLe16(firstFat,0xFFF8);PutLe16(firstFat+2,0xFFFF);}
    const std::uint64_t fat1=vo+static_cast<std::uint64_t>(reserved)*512;
    const std::uint64_t fat2=fat1+static_cast<std::uint64_t>(fatSectors)*512;
    if(!writeAt(fat1,firstFat,512)||!writeAt(fat2,firstFat,512)){error=L"Cannot initialize FAT copies.";return false;}
    return true;
}

bool CreateDiskImage(const std::wstring& path,std::uint64_t sizeMiB,CreateFs fs,CreateFormat format,std::wstring& error)
{
    if(sizeMiB<16||sizeMiB>2048){error=L"Image size must be between 16 and 2048 MiB.";return false;}
    const std::uint64_t dataBytes=sizeMiB*1024ull*1024ull;
    const std::uint64_t headerBytes=format==CreateFormat::Hdf?0x216ull:0ull;
    const std::wstring tempPath=path+L".project139.tmp";
    HANDLE file=CreateFileW(tempPath.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE){error=L"Cannot create image file. Windows error: "+std::to_wstring(GetLastError());return false;}
    bool ok=false;
    do {
        LARGE_INTEGER end{};end.QuadPart=static_cast<LONGLONG>(headerBytes+dataBytes);
        if(!SetFilePointerEx(file,end,nullptr,FILE_BEGIN)||!SetEndOfFile(file)){error=L"Cannot allocate requested image size.";break;}
        if(headerBytes) {
            BYTE h[0x216]{};memcpy(h,"RS-IDE",6);h[6]=0x1A;h[7]=0x11;h[8]=0;PutLe16(h+9,0x0216);
            BYTE* id=h+0x16;
            auto ataString=[&](unsigned offset,unsigned length,const char* value){
                for(unsigned i=0;i<length;i+=2){
                    const BYTE a=(i<strlen(value))?static_cast<BYTE>(value[i]):static_cast<BYTE>(' ');
                    const BYTE b=(i+1<strlen(value))?static_cast<BYTE>(value[i+1]):static_cast<BYTE>(' ');
                    id[offset+i]=b; id[offset+i+1]=a;
                }
            };
            PutLe16(id+0,0x0040);PutLe16(id+2,16383);PutLe16(id+6,16);PutLe16(id+12,63);
            ataString(20,20,"P1390000000000000001");
            ataString(46,8,"1.0");
            ataString(54,40,"PROJECT139 VIRTUAL DISK");
            PutLe16(id+98,0x0200);
            const std::uint32_t sectors=static_cast<std::uint32_t>(dataBytes/512);
            PutLe16(id+120,static_cast<std::uint16_t>(sectors));
            PutLe16(id+122,static_cast<std::uint16_t>(sectors>>16));
            LARGE_INTEGER headerPos{}; headerPos.QuadPart=0;
            DWORD headerWritten=0;
            if(!SetFilePointerEx(file,headerPos,nullptr,FILE_BEGIN)
                || !WriteFile(file,h,sizeof(h),&headerWritten,nullptr)
                || headerWritten!=sizeof(h)){error=L"Cannot write RS-IDE HDF header.";break;}
        }
        if(!CreateFatImageData(file,dataBytes,headerBytes,fs,error))break;
        ok=FlushFileBuffers(file)!=FALSE;if(!ok)error=L"Cannot flush completed image.";
    } while(false);
    CloseHandle(file);
    if(!ok){DeleteFileW(tempPath.c_str());return false;}
    if(!MoveFileExW(tempPath.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        error=L"Cannot move completed image into place. Windows error: "+std::to_wstring(GetLastError());DeleteFileW(tempPath.c_str());return false;
    }
    return true;
}

void CreateImageDialog(HWND hwnd)
{
    CreateDialogState options;
    if(!ShowCreateImageOptions(hwnd,options))return;
    wchar_t fileName[MAX_PATH]=L"NewDisk";
    const wchar_t* filter=nullptr; const wchar_t* ext=nullptr; const wchar_t* title=nullptr;
    if(options.format==CreateFormat::Hdf){filter=L"RS-IDE HDF image (*.hdf)\0*.hdf\0All files (*.*)\0*.*\0";ext=L"hdf";title=L"Create RS-IDE HDF image";}
    else if(options.format==CreateFormat::Raw){filter=L"RAW disk image (*.raw)\0*.raw\0All files (*.*)\0*.*\0";ext=L"raw";title=L"Create RAW disk image";}
    else {filter=L"IMG disk image (*.img)\0*.img\0All files (*.*)\0*.*\0";ext=L"img";title=L"Create IMG disk image";}
    OPENFILENAMEW save{};save.lStructSize=sizeof(save);save.hwndOwner=hwnd;save.lpstrFilter=filter;
    save.lpstrFile=fileName;save.nMaxFile=MAX_PATH;save.lpstrDefExt=ext;
    save.Flags=OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT|OFN_HIDEREADONLY;save.lpstrTitle=title;
    if(!GetSaveFileNameW(&save))return;
    std::wstring error;
    if(!CreateDiskImage(fileName,options.sizeMiB,options.fs,options.format,error)){
        MessageBoxW(hwnd,error.c_str(),kWindowTitle,MB_OK|MB_ICONERROR);return;
    }
    if(!LoadImage(fileName,error)){
        MessageBoxW(hwnd,(L"Image was created, but Project139 could not open it:\r\n"+error).c_str(),kWindowTitle,MB_OK|MB_ICONWARNING);return;
    }
    const wchar_t* fs=options.fs==CreateFs::Fat16?L"FAT16":L"FAT32";
    const wchar_t* fmt=options.format==CreateFormat::Hdf?L"RS-IDE HDF":(options.format==CreateFormat::Img?L"IMG":L"RAW");
    SetPanelText(g_statusBar,L"Created and opened "+std::wstring(fmt)+L" / "+fs+L" image.");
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
    AppendMenuW(fileMenu, MF_STRING, ID_FILE_SAVE, L"&Save");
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
        SetWindowSubclass(g_contentsList,ListSubclass,1,0);
        g_target=new DropTarget(g_contentsList); RegisterDragDrop(g_contentsList,g_target);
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
            CreateImageDialog(hwnd);
            return 0;
        case ID_FILE_OPEN:
            OpenImageDialog(hwnd);
            return 0;
        case ID_FILE_CLOSE:
            if(g_dirty && MessageBoxW(hwnd,L"Discard unsaved changes?",kWindowTitle,MB_YESNO|MB_ICONWARNING)!=IDYES)return 0;
            CloseImage();
            return 0;
        case ID_FILE_SAVE:
            if(!g_dirty){MessageBoxW(hwnd,L"No pending changes.",kWindowTitle,MB_OK|MB_ICONINFORMATION);return 0;}
            if(!SaveOverlay()) MessageBoxW(hwnd,L"Save failed.",kWindowTitle,MB_OK|MB_ICONERROR); else {UpdateImageUi();SetPanelText(g_statusBar,L"Saved.");}
            return 0;
        case ID_FILE_SAVE_AS:
            MessageBoxW(hwnd,L"Save As is not supported yet.",kWindowTitle,MB_OK|MB_ICONINFORMATION); return 0;
        case ID_FILE_EXIT:
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        case ID_HELP_ABOUT:
            MessageBoxW(hwnd,
                L"Project139 - HDF / VHD Manager\r\n"
                L"Stage: RAW / RS-IDE with FAT16/FAT32 import, export and folder support\r\n"
                L"VFAT long names, directory growth and FAT32 volume growth are supported.",
                kWindowTitle, MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        break;

    case WM_CLOSE:
        if(g_dirty) {
            int answer=MessageBoxW(hwnd,L"Save changes before closing?\r\nYes = Save, No = Discard, Cancel = Stay.",kWindowTitle,MB_YESNOCANCEL|MB_ICONWARNING);
            if(answer==IDCANCEL) return 0;
            if(answer==IDYES && !SaveOverlay()) { MessageBoxW(hwnd,L"Save failed. The image will remain open.",kWindowTitle,MB_OK|MB_ICONERROR); return 0; }
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if(g_contentsList) RevokeDragDrop(g_contentsList);
        if(g_target){g_target->Release();g_target=nullptr;}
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
    OleInitialize(nullptr);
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

    OleUninitialize();
    return static_cast<int>(message.wParam);
}
