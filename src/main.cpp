#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <windowsx.h>
#include <cwctype>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>

#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <array>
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

struct FatItem { std::wstring name; bool dir=false; std::uint32_t cluster=0; std::uint32_t size=0; std::array<BYTE,11> shortName{}; };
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
bool FatImportFile(const std::wstring& path,std::wstring& error){
 HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(f==INVALID_HANDLE_VALUE){error=L"Cannot open: "+path;return false;}
 LARGE_INTEGER z{};
 if(!GetFileSizeEx(f,&z)||z.QuadPart<0||z.QuadPart>0xFFFFFFFFll){CloseHandle(f);error=L"File exceeds the FAT 32-bit file-size limit.";return false;}
 const std::wstring name=FileNameOnly(path);if(name.empty()||name.size()>255){CloseHandle(f);error=L"VFAT filename must contain 1..255 UTF-16 characters.";return false;}
 for(const auto& it:g_fat.items)if(_wcsicmp(it.name.c_str(),name.c_str())==0){CloseHandle(f);error=L"Name already exists: "+name;return false;}
 BYTE shortName[11];if(!FatMakeShortAlias(name,shortName)){CloseHandle(f);error=L"Cannot generate a unique FAT short-name alias.";return false;}
 std::vector<BYTE> data;
 try{data.resize(static_cast<std::size_t>(z.QuadPart));}
 catch(...){CloseHandle(f);error=L"Not enough memory to stage this file for import.";return false;}
 std::size_t pos=0;
 while(pos<data.size()){
  DWORD got=0,ask=static_cast<DWORD>((std::min)(data.size()-pos,static_cast<std::size_t>(1<<20)));
  if(!ReadFile(f,data.data()+pos,ask,&got,nullptr)||!got){CloseHandle(f);error=L"Read error: "+name;return false;}
  pos+=got;
 }
 CloseHandle(f);
 const std::size_t cb=static_cast<std::size_t>(g_fat.spc)*512;
 const std::size_t need=data.empty()?0:(data.size()+cb-1)/cb;
 std::vector<std::uint32_t> chain;
 if(g_fat.fat32){
  if(!FatAlloc32(need,chain)){error=L"Not enough free FAT32 clusters.";return false;}
 }else{
  std::wstring capacityError;
  if(!FatEnsureCapacity(need,capacityError)){error=capacityError;return false;}
  std::vector<std::uint16_t> chain16;
  if(!FatAlloc(need,chain16)){error=L"Not enough free FAT16 clusters.";return false;}
  chain.assign(chain16.begin(),chain16.end());
 }
 std::vector<BYTE> block(cb);pos=0;
 for(auto cluster:chain){
  std::fill(block.begin(),block.end(),0);
  const std::size_t n=(std::min)(cb,data.size()-pos);
  if(n)memcpy(block.data(),data.data()+pos,n);
  const std::uint32_t sec=g_fat.dataStart+(cluster-2)*g_fat.spc;
  if(!ImageWriteAt(FatOffset(sec),block.data(),static_cast<DWORD>(cb))){error=L"Data write failed.";return false;}
  pos+=n;
 }
 BYTE entry[32]{};memcpy(entry,shortName,11);entry[11]=0x20;
 const std::uint32_t first=chain.empty()?0:chain.front();
 entry[26]=static_cast<BYTE>(first);entry[27]=static_cast<BYTE>(first>>8);
 if(g_fat.fat32){entry[20]=static_cast<BYTE>(first>>16);entry[21]=static_cast<BYTE>(first>>24);}
 const std::uint32_t len=static_cast<std::uint32_t>(data.size());
 entry[28]=static_cast<BYTE>(len);entry[29]=static_cast<BYTE>(len>>8);entry[30]=static_cast<BYTE>(len>>16);entry[31]=static_cast<BYTE>(len>>24);
 const auto entries=FatBuildEntries(name,shortName,entry);
 if(!FatAddEntries(entries,error))return false;
 return FatReadDir(g_fat.root,g_fat.current);
}
bool FatCreateDirectory(const std::wstring& name,std::uint32_t& newCluster,std::wstring& error){
 if(name.empty()||name.size()>255){error=L"Directory name must contain 1..255 UTF-16 characters.";return false;}
 for(const auto& it:g_fat.items)if(_wcsicmp(it.name.c_str(),name.c_str())==0){error=L"Name already exists: "+name;return false;}
 BYTE shortName[11];if(!FatMakeShortAlias(name,shortName)){error=L"Cannot generate a unique directory short-name alias.";return false;}
 std::vector<std::uint32_t> allocated;
 if(g_fat.fat32){if(!FatAlloc32(1,allocated)){error=L"No free cluster for new directory.";return false;}}
 else{std::vector<std::uint16_t> c16;if(!FatAlloc(1,c16)){error=L"No free cluster for new directory.";return false;}allocated.push_back(c16[0]);}
 newCluster=allocated[0];
 const std::size_t cb=static_cast<std::size_t>(g_fat.spc)*512;std::vector<BYTE> contents(cb,0);
 auto makeDot=[&](BYTE* e,const char* label,std::uint32_t cluster){
  memset(e,' ',11);e[0]='.';if(label[1]=='.')e[1]='.';
  e[11]=0x10;e[26]=static_cast<BYTE>(cluster);e[27]=static_cast<BYTE>(cluster>>8);
  if(g_fat.fat32){e[20]=static_cast<BYTE>(cluster>>16);e[21]=static_cast<BYTE>(cluster>>24);}
 };
 const std::uint32_t parent=(g_fat.root?(g_fat.fat32?g_fat.rootCluster:0):g_fat.current);
 makeDot(contents.data(),".",newCluster);makeDot(contents.data()+32,"..",parent);
 const auto dataOff=FatOffset(g_fat.dataStart+(newCluster-2)*g_fat.spc);
 if(!ImageWriteAt(dataOff,contents.data(),static_cast<DWORD>(contents.size()))){error=L"Cannot initialize new directory.";return false;}
 BYTE entry[32]{};memcpy(entry,shortName,11);entry[11]=0x10;
 entry[26]=static_cast<BYTE>(newCluster);entry[27]=static_cast<BYTE>(newCluster>>8);
 if(g_fat.fat32){entry[20]=static_cast<BYTE>(newCluster>>16);entry[21]=static_cast<BYTE>(newCluster>>24);}
 const auto entries=FatBuildEntries(name,shortName,entry);
 if(!FatAddEntries(entries,error))return false;
 return FatReadDir(g_fat.root,g_fat.current);
}
bool FatImportPath(const std::wstring& path,std::wstring& error){
 const DWORD attr=GetFileAttributesW(path.c_str());
 if(attr==INVALID_FILE_ATTRIBUTES){error=L"Cannot access: "+path;return false;}
 if(!(attr&FILE_ATTRIBUTE_DIRECTORY))return FatImportFile(path,error);
 const std::wstring name=FileNameOnly(path);std::uint32_t cluster=0;
 if(!FatCreateDirectory(name,cluster,error))return false;
 const bool parentRoot=g_fat.root;const std::uint32_t parentCurrent=g_fat.current;const std::wstring parentPath=g_fat.path;
 if(!FatReadDir(false,cluster)){error=L"Cannot open newly created directory: "+name;return false;}
 g_fat.path+=(g_fat.path==L"\\"?L"":L"\\")+name;
 WIN32_FIND_DATAW fd{};const std::wstring pattern=path+L"\\*";
 HANDLE find=FindFirstFileW(pattern.c_str(),&fd);
 if(find==INVALID_HANDLE_VALUE){error=L"Cannot enumerate directory: "+path;FatReadDir(parentRoot,parentCurrent);g_fat.path=parentPath;return false;}
 bool ok=true;
 do{
  if(wcscmp(fd.cFileName,L".")==0||wcscmp(fd.cFileName,L"..")==0)continue;
  const std::wstring child=path+L"\\"+fd.cFileName;
  if(!FatImportPath(child,error)){ok=false;break;}
 }while(FindNextFileW(find,&fd));
 FindClose(find);
 if(!FatReadDir(parentRoot,parentCurrent)){error=L"Cannot return to parent directory after importing: "+path;return false;}
 g_fat.path=parentPath;
 return ok;
}
bool FatReadFile(const FatItem& it,std::vector<BYTE>& data){data.clear();if(!it.size)return true;std::vector<std::uint32_t> ch;if(!FatChain(it.cluster,ch))return false;size_t cb=(size_t)g_fat.spc*512;if(ch.size()*cb<it.size)return false;data.resize(it.size);size_t pos=0;for(auto c:ch){if(pos>=data.size())break;size_t n=(std::min)(cb,data.size()-pos);auto sec=g_fat.dataStart+(c-2)*g_fat.spc;if(!ImageReadAt(FatOffset(sec),data.data()+pos,(DWORD)n))return false;pos+=n;}return pos==data.size();}
bool FatExportToTemp(const FatItem& it,std::wstring& path,std::wstring& error){std::vector<BYTE>d;if(!FatReadFile(it,d)){error=L"Cannot read FAT16/FAT32 file.";return false;}wchar_t t[MAX_PATH]{};if(!GetTempPathW(MAX_PATH,t)){error=L"Cannot locate temp folder.";return false;}std::wstring dir=std::wstring(t)+L"Project139-DnD";CreateDirectoryW(dir.c_str(),nullptr);path=dir+L"\\"+it.name;HANDLE f=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY,nullptr);if(f==INVALID_HANDLE_VALUE){error=L"Cannot create temporary file.";return false;}size_t p=0;while(p<d.size()){DWORD n=0,a=(DWORD)(std::min)(d.size()-p,(size_t)(1<<20));if(!WriteFile(f,d.data()+p,a,&n,nullptr)||!n){CloseHandle(f);error=L"Temporary file write failed.";return false;}p+=n;}CloseHandle(f);return true;}
class DragSrc:public IDropSource{LONG refs=1;public:HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void**p)override{if(!p)return E_POINTER;*p=nullptr;if(i==IID_IUnknown||i==IID_IDropSource){*p=this;AddRef();return S_OK;}return E_NOINTERFACE;}ULONG STDMETHODCALLTYPE AddRef()override{return InterlockedIncrement(&refs);}ULONG STDMETHODCALLTYPE Release()override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc,DWORD k)override{if(esc)return DRAGDROP_S_CANCEL;return(k&MK_LBUTTON)?S_OK:DRAGDROP_S_DROP;}HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD)override{return DRAGDROP_S_USEDEFAULTCURSORS;}};
class DropTarget:public IDropTarget{LONG refs=1;HWND owner;public:DropTarget(HWND h):owner(h){}HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void**p)override{if(!p)return E_POINTER;*p=nullptr;if(i==IID_IUnknown||i==IID_IDropTarget){*p=this;AddRef();return S_OK;}return E_NOINTERFACE;}ULONG STDMETHODCALLTYPE AddRef()override{return InterlockedIncrement(&refs);}ULONG STDMETHODCALLTYPE Release()override{ULONG n=InterlockedDecrement(&refs);if(!n)delete this;return n;}HRESULT STDMETHODCALLTYPE DragEnter(IDataObject*d,DWORD,POINTL,DWORD*e)override{FORMATETC f{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};*e=(g_fat.mounted&&d&&SUCCEEDED(d->QueryGetData(&f)))?DROPEFFECT_COPY:DROPEFFECT_NONE;return S_OK;}HRESULT STDMETHODCALLTYPE DragOver(DWORD,POINTL,DWORD*e)override{*e=g_fat.mounted?DROPEFFECT_COPY:DROPEFFECT_NONE;return S_OK;}HRESULT STDMETHODCALLTYPE DragLeave()override{return S_OK;}HRESULT STDMETHODCALLTYPE Drop(IDataObject*d,DWORD,POINTL,DWORD*e)override{*e=DROPEFFECT_NONE;FORMATETC f{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};STGMEDIUM m{};if(!d||FAILED(d->GetData(&f,&m)))return E_FAIL;HDROP h=(HDROP)m.hGlobal;UINT count=DragQueryFileW(h,0xFFFFFFFF,nullptr,0),ok=0;std::wstring errors;for(UINT i=0;i<count;++i){UINT n=DragQueryFileW(h,i,nullptr,0);std::wstring p(n+1,L'\0');DragQueryFileW(h,i,p.data(),n+1);p.resize(n);DWORD a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_DIRECTORY)){errors+=L"Folders are not supported: "+p+L"\r\n";continue;}std::wstring err;if(FatImportFile(p,err))++ok;else errors+=err+L"\r\n";}ReleaseStgMedium(&m);FatReadDir(g_fat.root,g_fat.current);FatRefresh();SetPanelText(g_statusBar,L"Imported "+std::to_wstring(ok)+L" file(s)"+(g_dirty?L" - unsaved":L""));if(!errors.empty())MessageBoxW(owner,errors.c_str(),kWindowTitle,MB_OK|MB_ICONWARNING);if(ok)*e=DROPEFFECT_COPY;return S_OK;}};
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
            MessageBoxW(hwnd, L"Image creation will be implemented in a later stage.",
                kWindowTitle, MB_OK | MB_ICONINFORMATION);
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
                L"Stage: RAW / RS-IDE with FAT16/FAT32 browsing and file import/export\r\n"
                L"FAT32 writes are staged in memory until File > Save.",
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
