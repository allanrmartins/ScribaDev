// The public executable only links system libraries. Commands handled here
// work even if no Python interpreter is installed or bundled.
#include "cli.hpp"
#include <cstdio>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <mach-o/dyld.h>
#endif
#define STRINGIFY1(x) #x
#define STRINGIFY(x) STRINGIFY1(x)
namespace fs=std::filesystem;

#ifdef _WIN32
using Arg=wchar_t;
static std::string utf8(const wchar_t* arg) {
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,arg,-1,nullptr,0,nullptr,nullptr);
    if (!n) throw std::runtime_error("invalid argument encoding");
    std::string s(n,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,arg,-1,s.data(),n,nullptr,nullptr);
    s.pop_back();
    return s;
}
#else
using Arg=char;
static std::string utf8(const char* arg) { return arg; }
#endif

static int write_result(const std::string& s) {
#ifdef _WIN32
    auto output=GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(output,&mode)) {
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,nullptr,0);
        if (!n) return 1;
        std::wstring data(n,'\0');
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.c_str(),-1,data.data(),n);
        DWORD written=0;
        for (int i=0;i<n-1;i+=int(written)) {
            auto chunk=std::min(8192,n-1-i);
            if (IS_HIGH_SURROGATE(data[i+chunk-1])) --chunk;
            if (!WriteConsoleW(output,data.data()+i,chunk,&written,nullptr) || written==0) return 1;
        }
        return 0;
    }
#endif
    return std::fwrite(s.data(),1,s.size(),stdout)==s.size() ? 0 : 1;
}

static int launch(const fs::path& exe,int argc,Arg** argv) {
    if (exe.stem()!="ScribaDevApp") {
        try {
            scriba::index::Strings args;
            for (int i=1;i<argc;++i) args.push_back(utf8(argv[i]));
            if (auto output=scriba::cli::dispatch(args,STRINGIFY(SCRIBA_VERSION)))
                return write_result(*output);
        } catch (const std::exception&) {
            // Desktop commands provide diagnostics for incompatible database versions.
        }
    }
    using Start=int (*)(const Arg*,int,Arg**);
#ifdef _WIN32
    auto lib=exe.parent_path()/"scriba_desktop.dll";
    auto handle=LoadLibraryExW(lib.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    auto start=handle ? reinterpret_cast<Start>(GetProcAddress(handle,"scriba_start")) : nullptr;
#else
    auto lib=exe.parent_path().parent_path()/"Frameworks/libscriba_desktop.dylib";
    if(!fs::exists(lib)) lib=exe.parent_path()/"libscriba_desktop.dylib";
    auto handle=dlopen(lib.c_str(),RTLD_NOW|RTLD_LOCAL);
    auto start=handle ? reinterpret_cast<Start>(dlsym(handle,"scriba_start")) : nullptr;
#endif
    if (!start) {
        std::cerr<<"ScribaDev: módulo de interface indisponível em "<<scriba::cli::pathUtf8(lib)<<"\n";
        return 1;
    }
    const int status = start(exe.c_str(),argc,argv);
    // Flush redirected CLI output before the GPU driver and its runtime unload.
    std::cout.flush();
    std::cerr.flush();
    std::fflush(stdout);
    std::fflush(stderr);
    return status;
}

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) {
    wchar_t path[32768];
    auto n=GetModuleFileNameW(nullptr,path,32768);
    if (!n || n>=32768) return 1;
    return launch(fs::path(path),argc,argv);
}
#else
int main(int argc,char** argv) {
    uint32_t n=0;
    _NSGetExecutablePath(nullptr,&n);
    std::string path(n,'\0');
    if (_NSGetExecutablePath(path.data(),&n)!=0) return 1;
    return launch(fs::canonical(path.c_str()),argc,argv);
}
#endif
