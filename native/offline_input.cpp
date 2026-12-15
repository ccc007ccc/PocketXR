// SPDX-License-Identifier: GPL-3.0-or-later
// Write an explicit phone-test controller pose. Ordinary WiVRn sessions never
// read this file. Only the user's private diagnostic run directories are valid.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

int main(int argc,char **argv) {
    try {
        if(argc!=8 && argc!=9) {
            std::cerr<<"Usage: pocketxr_offline_input run-directory x y z pitch-deg yaw-deg trigger [right-buttons]\n"; return 2;
        }
        std::filesystem::path directory=argv[1];
        constexpr const char *prefix="/data/user/0/com.vrchat.oculus.quest/files/pocketxr-runs/";
        auto absolute=directory.lexically_normal().string();
        auto run=absolute.substr(std::char_traits<char>::length(prefix));
        if(!absolute.starts_with(prefix) || run.empty() || run.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos)
            return 2;
        float x=std::stof(argv[2]),y=std::stof(argv[3]),z=std::stof(argv[4]);
        float pitch=std::stof(argv[5]),yaw=std::stof(argv[6]),trigger=std::stof(argv[7]);
        auto buttons=argc==9?std::stoul(argv[8]):0ul;
        if(buttons & ~19ul) return 2; // A, B and right stick click only.
        for(auto value:{x,y,z,pitch,yaw,trigger}) if(!std::isfinite(value)) return 2;
        if(std::abs(x)>10 || std::abs(y)>10 || std::abs(z)>10 || std::abs(pitch)>180 || std::abs(yaw)>180 || trigger<0 || trigger>1) return 2;
        constexpr double pi=3.141592653589793;
        auto p=pitch*pi/360, q=yaw*pi/360;
        auto temporary=directory/"offline-input.tmp";
        {
            std::ofstream output(temporary);
            // Keep the left hand at rest, outside the UI ray. Overlapping both
            // hands gives the game two competing pointers for one test click.
            output<<"0 -0.25 1.25 -0.4 0 0 0 1 0 0 0 0 0\n";
            output<<"1 "<<x<<' '<<y<<' '<<z<<' '
                <<std::sin(p)*std::cos(q)<<' '<<std::sin(q)*std::cos(p)<<' '
                <<-std::sin(q)*std::sin(p)<<' '<<std::cos(q)*std::cos(p)<<' '
                <<trigger<<" 0 0 0 "<<buttons<<'\n';
            if(!output) return 1;
        }
        struct stat owner{};
        if(::stat(directory.c_str(),&owner)!=0 || !S_ISDIR(owner.st_mode))
            throw std::runtime_error("Cannot read game diagnostic directory owner");
        char context[256];
        auto context_size=::getxattr(directory.c_str(),"security.selinux",context,sizeof(context));
        if(context_size<=0 || ::chown(temporary.c_str(),owner.st_uid,owner.st_gid)!=0
                || ::setxattr(temporary.c_str(),"security.selinux",context,context_size,0)!=0)
            throw std::system_error(errno,std::generic_category(),"Cannot assign game input file access");
        std::filesystem::permissions(temporary,std::filesystem::perms::owner_read|std::filesystem::perms::owner_write);
        std::filesystem::rename(temporary,directory/"offline-input.txt");
        return 0;
    } catch(const std::exception &error) { std::cerr<<"Offline input: "<<error.what()<<'\n'; return 1; }
}
