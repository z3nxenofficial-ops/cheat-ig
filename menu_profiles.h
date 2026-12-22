#pragma once
#include "menu_bridge.h"
#include "rr_module.h"
#include <Windows.h>
#include <algorithm>
#include <ctime>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Local profile storage; uses the existing atomic RobRun serializer.
namespace RRProfiles {
namespace fs=std::filesystem;
struct Info {std::string name;std::uint64_t created=0,lastUsed=0;bool builtin=false;};
inline fs::path root;
inline std::string active;
inline std::map<std::string,std::uint64_t> used;
using WeaponSkins = std::map<std::string, std::string>;
inline std::optional<WeaponSkins> weaponSkins;
inline constexpr int WeaponCategory = RR_SKIN_WEAPON_CATEGORY;
inline bool initialized=false;
inline std::string Lower(std::string value){for(auto& c:value)if(c>='A'&&c<='Z')c+=32;return value;}
inline bool Valid(const std::string& name){
    if(name.empty()||name.size()>32||name.front()==' '||name.back()==' '||Lower(name)=="default")return false;
    for(unsigned char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c==' '||c=='_'||c=='-'))return false;
    const auto lower=Lower(name);
    if(lower=="con"||lower=="prn"||lower=="aux"||lower=="nul")return false;
    if(lower.size()==4&&(lower.substr(0,3)=="com"||lower.substr(0,3)=="lpt")&&lower[3]>='1'&&lower[3]<='9')return false;
    return true;
}
inline fs::path Path(const std::string& name){return root/fs::path(name+".cfg");}
inline fs::path WeaponSkinsPath(const std::string& name) {
    return root / (name.empty() ? "weapon-skins.txt" : Lower(name) + ".weapon-skins");
}
inline std::optional<WeaponSkins> ReadWeaponSkins(const std::string& name) {
    std::ifstream file(WeaponSkinsPath(name));
    if (!file) return std::nullopt;
    WeaponSkins selections;
    std::string model, skin;
    for (int i = 0; i < RR_SKIN_COUNT && file >> model >> skin; ++i)
        selections[model] = skin;
    return selections;
}
inline std::string WeaponModelKey(const RR_SKIN_ITEM& item) {
    const std::string id = item.id;
    return id.substr(0, id.find("_s_"));
}
inline WeaponSkins CurrentWeaponSkins(const BR_Config& config) {
    if (weaponSkins) return *weaponSkins;
    const int legacy = config.skin_select_0;
    if (legacy < 0 || legacy >= RR_SKIN_COUNT) return {};
    const auto& item = rr_skin_catalog[legacy];
    if (item.category != WeaponCategory) return {};
    return {{WeaponModelKey(item), item.id}};
}
inline bool WriteWeaponSkins(const std::string& name, const WeaponSkins& selections) {
    if (root.empty()) return false;
    const auto target = WeaponSkinsPath(name);
    auto temporary = target;
    temporary += L".tmp";
    std::ofstream file(temporary, std::ios::trunc);
    if (!file) return false;
    for (const auto& selection : selections) file << selection.first << '\t' << selection.second << '\n';
    file.close();
    if (file && MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    std::error_code error;
    fs::remove(temporary, error);
    return false;
}
inline void SaveState(){
    std::ofstream file(root/L"state.ini.tmp",std::ios::trunc);if(!file)return;
    file<<active<<'\n';for(const auto& item:used)file<<item.first<<'\t'<<item.second<<'\n';file.close();
    if(file)MoveFileExW((root/L"state.ini.tmp").c_str(),(root/L"state.ini").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
inline void Initialize(){
    if(initialized)return;initialized=true;
    if(root.empty()){wchar_t executable[32768]{};if(!rr_config_base(executable,32768))return;root=fs::path(executable).parent_path()/L"configs";}
    std::error_code error;const bool fresh=!fs::exists(root,error);fs::create_directories(root,error);if(error)return;
    if(fresh){
        const auto legacy=root.parent_path()/L"RobRun.cfg";
        if(fs::is_regular_file(legacy,error)&&fs::copy_file(legacy,Path("RobRun"),fs::copy_options::none,error)){active="RobRun";SaveState();}
    }
    std::ifstream state(root/L"state.ini");std::string line;
    if(std::getline(state,line)&&(line=="Default"||Valid(line)))active=line;
    for(int i=0;i<512&&std::getline(state,line);++i){
        const auto split=line.find('\t');if(split==std::string::npos)continue;
        const auto name=line.substr(0,split);if(!Valid(name))continue;
        try{used[Lower(name)]=std::stoull(line.substr(split+1));}catch(...){}
    }
    weaponSkins = ReadWeaponSkins(active);
}
inline bool StoreWeaponSkins(WeaponSkins selections) {
    Initialize();
    if (!WriteWeaponSkins(active, selections)) return false;
    weaponSkins = std::move(selections);
    return true;
}
inline std::vector<Info> List(){
    Initialize();std::vector<Info> result{{"Default",0,0,true}};std::error_code error;
    fs::directory_iterator iterator(root,error),end;
    for(;!error&&iterator!=end;iterator.increment(error)){
        const auto& entry=*iterator;if(!entry.is_regular_file(error)||Lower(entry.path().extension().string())!=".cfg")continue;
        const auto name=entry.path().stem().string();if(!Valid(name))continue;
        WIN32_FILE_ATTRIBUTE_DATA attributes{};std::uint64_t created=0;
        if(GetFileAttributesExW(entry.path().c_str(),GetFileExInfoStandard,&attributes)){
            ULARGE_INTEGER stamp{};stamp.LowPart=attributes.ftCreationTime.dwLowDateTime;stamp.HighPart=attributes.ftCreationTime.dwHighDateTime;
            if(stamp.QuadPart>=116444736000000000ull)created=(stamp.QuadPart-116444736000000000ull)/10000000ull;
        }
        const auto stamp=used.find(Lower(name));result.push_back({name,created,stamp==used.end()?0:stamp->second,false});
    }
    std::sort(result.begin()+1,result.end(),[](const auto& a,const auto& b){return Lower(a.name)<Lower(b.name);});return result;
}
inline bool Exists(const std::string& name){for(const auto& item:List())if(Lower(item.name)==Lower(name))return true;return false;}
inline bool Load(const std::string& name){
    Initialize();
    if(name=="Default"){
        if(!WriteWeaponSkins(name,{}))return false;
        br_config_reset();weaponSkins=WeaponSkins{};
    }else{
        if(!Valid(name)||!br_config_load_file(Path(name).c_str()))return false;
        weaponSkins=ReadWeaponSkins(name);
    }
    active=name;if(name!="Default")used[Lower(name)]=std::uint64_t(std::time(nullptr));SaveState();return true;
}
inline bool Save(const std::string& name){
    Initialize();if(!Valid(name))return false;
    const auto previous=ReadWeaponSkins(name);
    if(!WriteWeaponSkins(name,CurrentWeaponSkins(*br_get())))return false;
    if(br_config_save_file(Path(name).c_str()))return true;
    if(previous)WriteWeaponSkins(name,*previous);
    else{std::error_code error;fs::remove(WeaponSkinsPath(name),error);}
    return false;
}
inline bool Create(const std::string& name,bool load){
    Initialize();if(!Valid(name)||Exists(name)||!Save(name))return false;
    if(load){active=name;used[Lower(name)]=std::uint64_t(std::time(nullptr));SaveState();}return true;
}
inline bool Remove(const std::string& name){
    Initialize();if(!Valid(name))return false;
    const bool removingActive=Lower(active)==Lower(name);
    if(removingActive&&!WriteWeaponSkins({},CurrentWeaponSkins(*br_get())))return false;
    std::error_code error;if(!fs::remove(Path(name),error)||error)return false;
    fs::remove(WeaponSkinsPath(name),error);
    used.erase(Lower(name));if(removingActive)active.clear();SaveState();return true;
}
}
