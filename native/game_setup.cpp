// SPDX-License-Identifier: GPL-3.0-or-later
// One-shot setup and refresh. Only the pinned, extracted ARM64 game
// installation is accepted. The APK, app data and system libraries are read-only.
#include <openssl/evp.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs=std::filesystem;
namespace {
using namespace std::string_literals;
constexpr auto apk_hash="0ca0ff50d13fdf2581e38072b4769c97af3dc0cf209280c9a23a0ede7420c1bc";
constexpr auto system_audio="62b4a3fcffb5a6d369ca8901868e03a9731e6a43caa00f6d614d4cb7b4bd2e89";
constexpr auto adapted_unity="15bf5c5b762fda3e04b9ce4b3eb1c0ad381b0eb197435810c2fbd3e43a0c8440";
constexpr auto original_xr="libpocketxr_original_oculusxr.so";
constexpr auto marker=".pocketxr-v1";
const std::map<std::string,std::string> originals{
    {"libvrapi.so","e4768dbe8b0bb76bc9ba9e58241dfab481c6ccaf0ce5b330291b5a87b6017c29"},
    {"libovrplatformloader.so","a1c5b1ec5bfc2ed17d52d9a2c2a2e4a9d5c127b53ef185baebcbb40da41bff45"},
    {"libOculusXRPlugin.so","7c65fe75f5efdce91b7657fdff6ba5f0e07f0bb4a89f1016f67e1295e7b9c1d1"},
    {"libunity.so","293411b681523a5be731b540b6b9e50f97a933f69fa318230f3ac49da63e2743"}
};
const std::array<std::string,4> adapters={"libvrapi.so","libOculusXRPlugin.so","libovrplatformloader.so","libpxaud0.so"};
void check(bool ok,const char *reason) { if(!ok) throw std::runtime_error(reason); }
std::string digest(const fs::path &path) {
    check(fs::is_regular_file(fs::symlink_status(path)),"FILE");
    std::ifstream input(path,std::ios::binary);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    check(input && ctx && EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr),"READ");
    std::array<char,65536> buffer;
    while(input) {
        input.read(buffer.data(),buffer.size());
        check(EVP_DigestUpdate(ctx.get(),buffer.data(),input.gcount()),"READ");
    }
    unsigned char bytes[EVP_MAX_MD_SIZE];
    unsigned int n=0;
    check(input.eof() && EVP_DigestFinal_ex(ctx.get(),bytes,&n) && n==32,"HASH");
    std::string out;
    for(unsigned i=0;i<n;++i) {
        constexpr char digits[]="0123456789abcdef";
        out+=digits[bytes[i]>>4];out+=digits[bytes[i]&15];
    }
    return out;
}
fs::path package(bool game) {
    auto *stream=popen(game?"/system/bin/pm path --user 0 com.vrchat.oculus.quest":
                            "/system/bin/pm path --user 0 org.pocketxr","r");
    check(stream,"PACKAGE");
    char line[1024]{};
    std::string result;
    while(fgets(line,sizeof(line),stream)) result+=line;
    check(pclose(stream)==0 && result.starts_with("package:/data/app/") &&
        result.ends_with("/base.apk\n") && result.find('\n')==result.size()-1,"PACKAGE");
    fs::path apk=result.substr(8,result.size()-9);
    check(fs::canonical(apk)==apk,"PACKAGE");
    return apk;
}
void idle() {
    int status=system("/system/bin/pidof com.vrchat.oculus.quest >/dev/null");
    check(WIFEXITED(status) && WEXITSTATUS(status)==1,"BUSY");
}
void validate_stock(const fs::path &stock) {
    check(fs::is_directory(fs::symlink_status(stock)) && !fs::exists(stock/marker) &&
        !fs::exists(stock/original_xr) && !fs::exists(stock/"libpxaud0.so"),"STOCK");
    for(auto &[name,hash]:originals) check(digest(stock/name)==hash,"STOCK");
}
void permissions(const fs::path &file,const fs::path &reference) {
    struct stat info{};
    check(!stat(reference.c_str(),&info) && !chown(file.c_str(),info.st_uid,info.st_gid) &&
        !chmod(file.c_str(),info.st_mode&0777),"OWNER");
    char label[256]{},current[256]{};
    auto n=getxattr(reference.c_str(),"security.selinux",label,sizeof(label));
    check(n>0,"LABEL");
    if(getxattr(file.c_str(),"security.selinux",current,sizeof(current))!=n ||
       !std::equal(label,label+n,current))
        check(!setxattr(file.c_str(),"security.selinux",label,n,0),"LABEL");
    int fd=open(file.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    check(fd>=0 && !fsync(fd),"SYNC");
    close(fd);
}
void validate_pair(const fs::path &stock,const fs::path &adapted) {
    validate_stock(stock);
    check(fs::is_directory(fs::symlink_status(adapted)) &&
        fs::is_regular_file(fs::symlink_status(adapted/marker)),"CONFLICT");
    std::set<std::string> expected{marker,original_xr,"libpxaud0.so"};
    for(const auto &entry:fs::directory_iterator(stock)) {
        auto name=entry.path().filename().string();
        expected.insert(name);
        check(fs::is_regular_file(entry.symlink_status()),"STOCK");
        if(!originals.contains(name)) check(fs::equivalent(entry.path(),adapted/name),"CONFLICT");
    }
    for(const auto &entry:fs::directory_iterator(adapted))
        check(fs::is_regular_file(entry.symlink_status()) && expected.erase(entry.path().filename().string()),"CONFLICT");
    check(expected.empty() && digest(adapted/"libunity.so")==adapted_unity &&
        digest(adapted/original_xr)==originals.at("libOculusXRPlugin.so"),"CONFLICT");
    std::ifstream record(adapted/marker);
    for(const auto &lib:adapters) {
        std::string hash;
        check(bool(record>>hash) && hash==digest(adapted/lib),"CONFLICT");
    }
    check((record>>std::ws).eof(),"CONFLICT");
}
bool matches_source(const fs::path &active,const fs::path &source) {
    return std::ranges::all_of(adapters,[&](const auto &lib) {
        return digest(active/lib)==digest(source/lib);
    });
}
void prepare(const fs::path &stock,const fs::path &stage,const fs::path &source) {
    validate_stock(stock);
    check(digest("/system/lib64/libaaudio.so")==system_audio,"AUDIO");
    check(fs::create_directory(stage),"STAGE");
    try {
        for(const auto &entry:fs::directory_iterator(stock)) {
            auto name=entry.path().filename().string();
            check(fs::is_regular_file(entry.symlink_status()),"STOCK");
            if(!originals.contains(name)) fs::create_hard_link(entry.path(),stage/name);
        }
        fs::create_hard_link(stock/"libOculusXRPlugin.so",stage/original_xr);
        auto reference=stock/"libvrapi.so";
        std::ofstream report(stage/marker);
        for(const auto &lib:adapters) {
            auto hash=digest(source/lib);
            fs::copy_file(source/lib,stage/lib);
            permissions(stage/lib,reference);
            report<<hash<<'\n';
        }
        report.close();
        check(bool(report),"WRITE");
        permissions(stage/marker,reference);
        // Derive the audio binding from the player's verified copy, never bundle game files.
        auto unity=stock/"libunity.so";
        std::string bytes(fs::file_size(unity),'\0');
        std::ifstream in(unity,std::ios::binary);
        check(bool(in.read(bytes.data(),bytes.size())),"READ");
        auto name="libaaudio.so\0"s;
        auto pos=bytes.find(name);
        check(pos!=std::string::npos && bytes.find(name,pos+1)==std::string::npos,"AUDIO");
        bytes.replace(pos,name.size(),"libpxaud0.so\0"s);
        std::ofstream out(stage/"libunity.so",std::ios::binary);
        out.write(bytes.data(),bytes.size()); out.close();
        check(bool(out),"WRITE");
        permissions(stage/"libunity.so",unity);
        permissions(stage,stock);
        validate_pair(stock,stage);
    } catch(...) { fs::remove_all(stage);throw; }
}
void exchange(const fs::path &active,const fs::path &other) {
    // No interval where halves of two different library sets can be loaded.
    check(!syscall(SYS_renameat2,AT_FDCWD,active.c_str(),AT_FDCWD,other.c_str(),2 /* RENAME_EXCHANGE */),"SWAP");
}
void run(const std::string &action) {
    check(geteuid()==0,"ROOT");
    check(action=="enable" || action=="restore" || action=="check" || action=="update","ACTION");
    auto source=package(false).parent_path()/"lib/arm64";
    check(fs::equivalent("/proc/self/exe",source/"libpocketxr_setup.so"),"SOURCE");
    auto apk=package(true),parent=apk.parent_path()/"lib",active=parent/"arm64",other=parent/".pocketxr-v1";
    check(fs::canonical(parent)==parent && fs::canonical(active)==active,"PACKAGE");
    int lock=open(parent.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    check(lock>=0 && flock(lock,LOCK_EX|LOCK_NB)==0,"LOCK");
    // Never hash a large APK on the game's hot path when an update would
    // have to wait for the same game process to exit anyway.
    if(action=="update" && fs::exists(active/marker)) idle();
    check(digest(apk)==apk_hash,"VERSION");
    bool enabled=fs::exists(active/marker);
    if(enabled) validate_pair(other,active);
    else validate_stock(active);
    if(action=="check" || (action=="restore" && !enabled) || (action=="enable" && enabled) ||
       (action=="update" && (!enabled || matches_source(active,source)))) {
        puts(enabled?"PX_ENABLED":"PX_STOCK");
        return;
    }
    idle();
    auto stage=parent/(".pocketxr-stage-"+std::to_string(getpid()));
    auto recheck=[&] {
        check(package(true)==apk && package(false).parent_path()/"lib/arm64"==source &&
              fs::equivalent("/proc/self/exe",source/"libpocketxr_setup.so"),"PACKAGE");
        idle();
    };
    if(action=="update") {
        // Keep the original backup untouched. Until verification succeeds the
        // old adapted directory is available for rollback under the stage name.
        prepare(other,stage,source);
        bool switched=false;
        try {
            recheck();
            exchange(active,stage);
            switched=true;
            check(!fsync(lock),"SYNC");
            validate_pair(other,active);
            check(matches_source(active,source),"SOURCE");
        } catch(...) {
            if(switched) {
                exchange(active,stage);
                check(!fsync(lock),"SYNC");
            }
            fs::remove_all(stage);
            throw;
        }
        fs::remove_all(stage);
        puts("PX_ENABLED");
        return;
    }
    if(!enabled) {
        if(fs::exists(other)) {
            // Completed restore interrupted after the directory exchange.
            validate_pair(active,other);
            fs::remove_all(other);
        }
        // Publish only a complete, validated set. A hard kill can at most
        // leave an unused staging directory. Never reuse unknown partial files.
        prepare(active,stage,source);
        check(!syscall(SYS_renameat2,AT_FDCWD,stage.c_str(),AT_FDCWD,other.c_str(),1 /* RENAME_NOREPLACE */),"STAGE");
        check(!fsync(lock),"SYNC");
    }
    recheck();
    exchange(active,other);
    check(!fsync(lock),"SYNC");
    if(enabled) {
        validate_pair(active,other);
        fs::remove_all(other);
        puts("PX_STOCK");
    } else {
        validate_pair(other,active);
        puts("PX_ENABLED");
    }
}
}
int main(int argc,char **argv) {
    setenv("PATH","/system/bin:/system_ext/bin",1);
    try { run(argc==2?argv[1]:"");return 0; }
    catch(const fs::filesystem_error &e) {fprintf(stderr,"PX_ERROR IO %d\n",e.code().value());}
    catch(const std::exception &e) {fprintf(stderr,"PX_ERROR %s\n",e.what());}
    return 1;
}
