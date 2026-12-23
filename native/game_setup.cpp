// SPDX-License-Identifier: GPL-3.0-or-later
// One-shot setup and refresh for extracted ARM64 libraries. The APK, app
// data and system libraries are read-only.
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
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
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
constexpr auto vrchat="com.vrchat.oculus.quest";
constexpr auto controller="org.pocketxr";
constexpr auto loader="libopenxr_loader.so";
constexpr auto platform_loader="libovrplatformloader.so";
constexpr auto legacy_platform="libovrplatform.so";
constexpr auto vrapi="libvrapi.so";
constexpr std::array<std::string_view,5> switchable={loader,vrapi,platform_loader,legacy_platform,"libvrintegrationloader.so"};
// Keep the existing backup location so v1 OpenXR installs stay restorable.
constexpr auto loader_marker=".pocketxr-openxr-v1";
bool valid_package(const std::string &name) {
    if (name.empty() || name.size()>255 || name.back()=='.' || name.find('.')==std::string::npos) return false;
    bool first=true;
    for(unsigned char c:name) {
        if(first ? !std::isalpha(c) : !(std::isalnum(c) || c=='_' || c=='.')) return false;
        first=c=='.';
    }
    return true;
}
std::string command_output(const std::string &command) {
    auto *stream=popen(command.c_str(),"r");
    check(stream,"PACKAGE");
    char line[1024]{};
    std::string result;
    while(fgets(line,sizeof(line),stream)) result+=line;
    check(pclose(stream)==0,"PACKAGE");
    return result;
}
fs::path package(const std::string &name) {
    check(valid_package(name),"PACKAGE");
    auto result=command_output("/system/bin/pm path --user 0 "+name);
    std::istringstream paths(result);
    std::string line;
    check(std::getline(paths,line) && line.starts_with("package:/data/app/") && line.ends_with("/base.apk"),"PACKAGE");
    fs::path apk=line.substr(8);
    while(std::getline(paths,line)) {
        check(name!=vrchat && name!=controller && line.starts_with("package:"),"PACKAGE");
        fs::path split=line.substr(8);
        check(split.parent_path()==apk.parent_path() && split.filename().string().starts_with("split_") &&
              split.extension()==".apk" && fs::canonical(split)==split,"PACKAGE");
    }
    check(fs::canonical(apk)==apk,"PACKAGE");
    return apk;
}
void idle(const std::string &game) {
    check(valid_package(game),"PACKAGE");
    int status=system(("/system/bin/pidof "+game+" >/dev/null").c_str());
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
// Only loaders present in the original APK can be switched. XR games with
// neither Platform SDK name get a separate Horizon client in the adapted
// directory. It must never appear among the originals on restore.
struct LoaderPlan {
    std::string package_name;
    std::map<std::string,std::string> files;
    void add(const std::string &argument) {
        auto pos=argument.find('=');
        auto name=argument.substr(0,pos);
        check(pos!=std::string::npos && std::ranges::find(switchable,name)!=switchable.end() &&
              files.emplace(name,argument.substr(pos+1)).second,"PACKAGE");
    }
    const char *reference() const { return files.contains(loader) ? loader : vrapi; }
    bool java_only() const { return !files.contains(platform_loader) && !files.contains(legacy_platform); }
    std::string source_name(const std::string &file) const {
        // Older games can ship only the short name. When both names exist,
        // libovrplatform.so is an alias linked against the canonical loader.
        return file==legacy_platform && !files.contains(platform_loader) ? platform_loader : file;
    }
    void validate_stock_dir(const fs::path &stock) const {
        check(fs::is_directory(fs::symlink_status(stock)) && !fs::exists(stock/loader_marker) &&
              !fs::exists(stock/marker),"STOCK");
        for(auto lib:switchable) check(fs::exists(stock/lib)==files.contains(std::string(lib)),"STOCK");
        for(const auto &[file,hash]:files) check(digest(stock/file)==hash,"STOCK");
    }
    bool current(const fs::path &active,const fs::path &source) const {
        if(java_only() && (!fs::exists(active/platform_loader) ||
            digest(active/platform_loader)!=digest(source/platform_loader))) return false;
        return std::ranges::all_of(files,[&](const auto &entry) {
            return digest(active/entry.first)==digest(source/source_name(entry.first));
        });
    }
    void validate(const fs::path &stock,const fs::path &adapted) const {
        validate_stock_dir(stock);
        check(fs::is_directory(fs::symlink_status(adapted)) &&
              fs::is_regular_file(fs::symlink_status(adapted/loader_marker)),"CONFLICT");
        std::ifstream record(adapted/loader_marker);
        std::string name,before,after;
        check(bool(record>>name>>before) && name==package_name,"CONFLICT");
        const bool supplied=before=="v3";
        if(supplied || before=="v2") {
            for(const auto &[file,hash]:files)
                check(bool(record>>name>>before>>after) && name==file && before==hash &&
                      after==digest(adapted/file),"CONFLICT");
            if(supplied) check(java_only() && bool(record>>name>>before>>after) &&
                name==platform_loader && before=="added" && after==digest(adapted/platform_loader),"CONFLICT");
        } else {
            // v1 stored just the OpenXR hash pair, then optionally Platform.
            // Other components must still be the original hard links.
            check(files.contains(loader) && before==files.at(loader) && bool(record>>after) &&
                  after==digest(adapted/loader),"CONFLICT");
            for(const auto &[file,hash]:files) {
                if(file==loader) continue;
                if(file==platform_loader && (record>>before)) {
                    check(before==hash && bool(record>>after) && after==digest(adapted/file),"CONFLICT");
                } else check(fs::equivalent(stock/file,adapted/file),"CONFLICT");
            }
        }
        check((record>>std::ws).eof(),"CONFLICT");
        std::set<fs::path> expected{loader_marker};
        if(supplied) expected.insert(platform_loader);
        for(const auto &entry:fs::directory_iterator(stock)) {
            const auto file=entry.path().filename();
            check(fs::is_regular_file(entry.symlink_status()),"STOCK");
            if(!files.contains(file.string())) check(fs::equivalent(entry.path(),adapted/file),"CONFLICT");
            expected.insert(file);
        }
        for(const auto &entry:fs::directory_iterator(adapted))
            check(fs::is_regular_file(entry.symlink_status()) && expected.erase(entry.path().filename()),"CONFLICT");
        check(expected.empty(),"CONFLICT");
    }
    void stage_loader(const fs::path &stock,const fs::path &stage,const fs::path &source) const {
        validate_stock_dir(stock);
        check(fs::create_directory(stage),"STAGE");
        try {
            for(const auto &entry:fs::directory_iterator(stock)) {
                check(fs::is_regular_file(entry.symlink_status()),"STOCK");
                if(!files.contains(entry.path().filename().string()))
                    fs::create_hard_link(entry.path(),stage/entry.path().filename());
            }
            std::ofstream record(stage/loader_marker);
            record<<package_name<<(java_only()?"\nv3\n":"\nv2\n");
            for(const auto &[file,hash]:files) {
                auto input=source/source_name(file);
                auto replacement=digest(input);
                fs::copy_file(input,stage/file);
                permissions(stage/file,stock/file);
                record<<file<<' '<<hash<<' '<<replacement<<'\n';
            }
            if(java_only()) {
                auto input=source/platform_loader;
                auto hash=digest(input);
                fs::copy_file(input,stage/platform_loader);
                permissions(stage/platform_loader,stock/reference());
                record<<platform_loader<<" added "<<hash<<'\n';
            }
            record.close();
            check(bool(record),"WRITE");
            permissions(stage/loader_marker,stock/reference());
            permissions(stage,stock);
            validate(stock,stage);
        } catch(...) { fs::remove_all(stage); throw; }
    }
};

void run(const std::string &action,const LoaderPlan *plan) {
    check(geteuid()==0,"ROOT");
    check(action=="enable" || action=="restore" || action=="check" || action=="update","ACTION");
    auto source=package(controller).parent_path()/"lib/arm64";
    check(fs::equivalent("/proc/self/exe",source/"libpocketxr_setup.so"),"SOURCE");
    const std::string game=plan ? plan->package_name : vrchat;
    if(plan) {
        check(valid_package(game) && game!=vrchat && game!=controller && !game.starts_with("org.pocketxr."),"PACKAGE");
        check(plan->files.contains(loader) || plan->files.contains(vrapi),"PACKAGE");
        for(const auto &[file,hash]:plan->files)
            check(hash.size()==64 && hash.find_first_not_of("0123456789abcdef")==std::string::npos,"PACKAGE");
        if(action!="restore") {
            auto launchable=[&](const std::string &category) {
                auto component=command_output("/system/bin/cmd package resolve-activity --brief --user 0 "
                    "-a android.intent.action.MAIN -c "+category+" -p "+game);
                return component.starts_with(game+"/") || component.contains("\n"+game+"/");
            };
            check(launchable("com.oculus.intent.category.VR") ||
                  launchable("org.khronos.openxr.intent.category.IMMERSIVE_HMD"),"PACKAGE");
        }
    }
    const auto tag=plan ? loader_marker : marker;
    auto apk=package(game),parent=apk.parent_path()/"lib",active=parent/"arm64",other=parent/tag;
    check(fs::canonical(parent)==parent && fs::canonical(active)==active,"PACKAGE");
    int lock=open(parent.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    check(lock>=0 && flock(lock,LOCK_EX|LOCK_NB)==0,"LOCK");
    // Never hash a large APK on the game's hot path when an update would
    // have to wait for the same game process to exit anyway.
    if(action=="update" && fs::exists(active/tag)) idle(game);
    if(!plan) check(digest(apk)==apk_hash,"VERSION");
    auto verify=[&](const auto &stock,const auto &adapted) {
        if(plan) plan->validate(stock,adapted);
        else validate_pair(stock,adapted);
    };
    auto build=[&](const auto &stock,const auto &stage) {
        if(plan) plan->stage_loader(stock,stage,source);
        else prepare(stock,stage,source);
    };
    auto current=[&] {
        return plan ? plan->current(active,source) : matches_source(active,source);
    };
    bool enabled=fs::exists(active/tag);
    if(enabled) verify(other,active);
    else if(plan) plan->validate_stock_dir(active);
    else validate_stock(active);
    if(action=="check" || (action=="restore" && !enabled) || (action=="enable" && enabled) ||
       (action=="update" && (!enabled || current()))) {
        puts(enabled?"PX_ENABLED":"PX_STOCK");
        return;
    }
    idle(game);
    auto stage=parent/(".pocketxr-stage-"+std::to_string(getpid()));
    auto recheck=[&] {
        check(package(game)==apk && package(controller).parent_path()/"lib/arm64"==source &&
              fs::equivalent("/proc/self/exe",source/"libpocketxr_setup.so"),"PACKAGE");
        idle(game);
    };
    if(action=="update") {
        // Keep the original backup untouched. Until verification succeeds the
        // old adapted directory is available for rollback under the stage name.
        build(other,stage);
        bool switched=false;
        try {
            recheck();
            exchange(active,stage);
            switched=true;
            check(!fsync(lock),"SYNC");
            verify(other,active);
            check(current(),"SOURCE");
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
            verify(active,other);
            fs::remove_all(other);
        }
        // Publish only a complete, validated set. A hard kill can at most
        // leave an unused staging directory. Never reuse unknown partial files.
        build(active,stage);
        check(!syscall(SYS_renameat2,AT_FDCWD,stage.c_str(),AT_FDCWD,other.c_str(),1 /* RENAME_NOREPLACE */),"STAGE");
        check(!fsync(lock),"SYNC");
    }
    recheck();
    exchange(active,other);
    try {
        check(!fsync(lock),"SYNC");
        if(enabled) verify(active,other);
        else verify(other,active);
    } catch(...) {
        exchange(active,other);
        check(!fsync(lock),"SYNC");
        throw;
    }
    if(enabled) {
        fs::remove_all(other);
        puts("PX_STOCK");
    } else {
        puts("PX_ENABLED");
    }
}
}
int main(int argc,char **argv) {
    setenv("PATH","/system/bin:/system_ext/bin",1);
    try {
        if(argc>=4 && argc<=3+int(switchable.size())) {
            LoaderPlan plan{argv[2],{}};
            for(int i=3;i<argc;++i) plan.add(argv[i]);
            run(argv[1],&plan);
        } else run(argc==2?argv[1]:"",nullptr);
        return 0;
    }
    catch(const fs::filesystem_error &e) {fprintf(stderr,"PX_ERROR IO %d\n",e.code().value());}
    catch(const std::exception &e) {fprintf(stderr,"PX_ERROR %s\n",e.what());}
    return 1;
}
