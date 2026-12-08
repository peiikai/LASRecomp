#include "../runtime/achievements.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
using namespace achievements;
using Save = std::array<uint8_t, SaveSize>;
static Save fresh() { Save s{}; s[0]=14; s[8]=1; s[0x5388]='L'; return s; }
static void put(Save &s,unsigned off,uint64_t n,unsigned bytes=8) {
    for(unsigned i=0;i<bytes;++i)s[off+i]=(n>>(8*i))&255;
}
static size_t idx(const char *id){for(size_t i=0;i<catalog().size();++i)if(!strcmp(catalog()[i].id,id))return i;assert(0);return 0;}
static bool has(const std::vector<size_t>& got,const char *id) {
    for(auto i:got)if(!strcmp(catalog()[i].id,id))return true;
    return false;
}
int main(int argc,char **argv) {
    assert(argc==2); std::string path=argv[1];
    std::set<std::string> ids;
    for(const auto &r:catalog()) { assert(ids.insert(r.id).second); assert(r.bytes<=8); assert(r.offset+r.bytes<=SaveSize); }
    assert(catalog().size()==184);
    Tracker tr; assert(tr.open(path)); Save s=fresh();
    assert(tr.sample(s.data(),s.size()).empty());
    const uint64_t shells20=(1ULL<<20)-1, shells40=(1ULL<<40)-1;
    put(s,0x5548,shells20);auto got=tr.sample(s.data(),s.size());
    assert(got.size()==2 && has(got,"LA-017") && has(got,"LA-021"));
    assert(tr.sample(s.data(),s.size()).empty());
    // Returning to an earlier save cannot earn the same unlock again.
    put(s,0x5548,0);tr.sample(s.data(),s.size());put(s,0x5548,shells20);
    assert(tr.sample(s.data(),s.size()).empty());
    Tracker restarted;assert(restarted.open(path));
    Save blank=fresh();restarted.sample(blank.data(),blank.size());
    assert(restarted.sample(s.data(),s.size()).empty());
    // Opening a completed file establishes a baseline, including when the same UUID is reloaded.
    put(s,0x5548,(1ULL<<50)-1);tr.baseline();
    assert(tr.sample(s.data(),s.size()).empty());
    put(s,0x5548,0);tr.sample(s.data(),s.size());put(s,0x5548,(1ULL<<50)-1);
    assert(tr.sample(s.data(),s.size()).empty());
    s[8]=2;put(s,0x5548,0);assert(tr.sample(s.data(),s.size()).empty());
    put(s,0x5548,shells40);got=tr.sample(s.data(),s.size());assert(got.size()==1 && has(got,"LA-025"));
    // Unused bits and health refills are not collectibles.
    put(s,0x5548,shells40|(1ULL<<63));put(s,0x5550,1ULL<<63);put(s,0x5544,80,2);
    assert(tr.sample(s.data(),s.size()).empty());
    put(s,0x5550,0xffff);got=tr.sample(s.data(),s.size());assert(got.size()==2&&has(got,"LA-001")&&has(got,"LA-005"));
    put(s,0x5558,3,2);assert(tr.sample(s.data(),s.size()).empty());  // 9 hearts
    put(s,0x5558,7,2);got=tr.sample(s.data(),s.size());assert(got.size()==1&&has(got,"LA-012"));
    // A fairy in a bottle isn't a new bottle; ownership bits are the source.
    s[0x5580]=7;assert(tr.sample(s.data(),s.size()).empty());
    put(s,0x5568,0xe000,4);got=tr.sample(s.data(),s.size());assert(got.size()==3&&has(got,"LA-072"));
    // Snapshot truncation invalidates tracking safely.
    assert(tr.sample(s.data(),100).empty());
    assert(tr.sample(s.data(),s.size()).empty());
    // Failed writes do not announce or mark an unlock; an invalid history isn't overwritten.
    Tracker bad;assert(!bad.open(path+"/missing/log"));
    bad.sample(blank.data(),blank.size());assert(bad.sample(s.data(),s.size()).empty());
    Tracker writefail;assert(writefail.open(path+"-missing-dir/log"));
    blank[8]=s[8];
    writefail.sample(blank.data(),blank.size());assert(writefail.sample(s.data(),s.size()).empty());
    assert(!writefail.error().empty());
    // A torn append doesn't swallow a later, complete record.
    {std::ofstream f(path,std::ios::app);f<<"LA-027 123";}
    Tracker torn;assert(torn.open(path));assert(!torn.unlocked(idx("LA-027")));
    torn.sample(blank.data(),blank.size());put(blank,0x5568,1,4);
    assert(has(torn.sample(blank.data(),blank.size()),"LA-052"));
    Tracker reread;assert(reread.open(path));assert(reread.unlocked(idx("LA-052")));
    // Every catalog entry must be reachable from a fresh live baseline.
    for (size_t i=0; i<catalog().size(); ++i) {
        const Rule &r=catalog()[i];
        Tracker single; assert(single.open(path+"-rule-"+std::to_string(i)));
        Save probe=fresh(); single.sample(probe.data(),probe.size());
        uint64_t value=0;
        if(r.mode==Rule::Live) { assert(r.level); continue; }  // (earned during play: achievements_live_tick)
        if(r.mode==Rule::Event) { assert(r.offset<64 && progress(r,probe.data())==0); continue; }  // (raised by ach_events.c)
        if(r.mode==Rule::Set) { assert(r.section==Section::Trophies && (r.offset<(unsigned)Section::Trophies || r.offset==99)); continue; }  // (the overlay: every rule of a tab)
        if(r.mode==Rule::Rando) { assert(r.offset>=1 && r.offset<=64 && r.section==Section::Randomizer && progress(r,probe.data())==0); continue; }  // (rando_ach.c)
        if(r.mode==Rule::Hearts) { put(probe,0x5558,0x1ff,2);put(probe,0x5550,0xffffffff); }
        else if(r.mode==Rule::Dungeons) { for(unsigned rec:{0,2,4,6,8,10,12,14,18}) probe[0xe0+0x10*rec+1]=(uint8_t)r.mask; }
        else {
            if(r.mode==Rule::Bits||r.mode==Rule::Deathless)value=r.mask;
            else if(r.mode==Rule::Equal||r.mode==Rule::AtLeast)value=r.target;
            else { unsigned left=r.target;for(unsigned b=0;b<64 && left;++b)if(r.mask&(1ULL<<b)){value|=1ULL<<b;--left;}assert(left==0); }
            put(probe,r.offset,value,r.bytes);
        }
        assert(has(single.sample(probe.data(),probe.size()),r.id));
    }
    // The new kinds: a value at least the target, all 9 dungeons' items, and a Bits rule's second flag.
    {
        Save k=fresh(); put(k,0x5540,998,4); assert(progress(catalog()[idx("LA-092")],k.data())==998);
        Tracker kinds; assert(kinds.open(path+"-kinds")); kinds.sample(k.data(),k.size());
        put(k,0x5540,1500,4); assert(kinds.sample(k.data(),k.size()).empty());
        put(k,0x5540,9999,4); got=kinds.sample(k.data(),k.size()); assert(got.size()==1&&has(got,"LA-092"));
        for(unsigned rec:{0,2,4,6,8,10,12,14}) k[0xe0+0x10*rec+1]=0xf;
        k[0xe0+0x10*16+1]=7;  // (record 16 is not a dungeon)
        assert(progress(catalog()[idx("LA-093")],k.data())==8 && kinds.sample(k.data(),k.size()).empty());
        k[0xe0+0x10*18+1]=3; assert(kinds.sample(k.data(),k.size()).empty());
        k[0xe0+0x10*18+1]=7; got=kinds.sample(k.data(),k.size()); assert(got.size()==1&&has(got,"LA-093"));
        k[0x5de4]=0x80; got=kinds.sample(k.data(),k.size());  // GetMagicPowder: the Toadstool was found and traded
        assert(got.size()==2&&has(got,"LA-082")&&has(got,"LA-083"));
        put(k,0x556c,0x7c,4); got=kinds.sample(k.data(),k.size()); assert(got.size()==2&&has(got,"LA-084")&&has(got,"LA-085"));
        // Recent: newest first, and the same order after reading the history back
        auto r=kinds.recent(); assert(r.size()==6 && !strcmp(catalog()[r[0]].id,"LA-085") && !strcmp(catalog()[r[1]].id,"LA-084"));
        assert(!strcmp(catalog()[r.back()].id,"LA-092"));
        Tracker back; assert(back.open(path+"-kinds")); assert(back.recent()==r);
        assert(back.reset() && back.recent().empty());
        // Live rules: never from the save (not even on import), only award(); once.
        Tracker live; assert(live.open(path+"-live"));
        Save z=fresh(); z[0x5e20]|=0x02;  // DoorOpen_Btl_L01_04G_Boss (769) already set
        assert(live.sample(z.data(),z.size()).empty() && !live.unlocked(idx("LA-096")));
        assert(live.award(idx("LA-096")) && live.unlocked(idx("LA-096")) && !live.award(idx("LA-096")));
        assert(live.recent()[0]==idx("LA-096"));
        // A Dream Come True: the Wind Fish awake with no death on the file
        Save dz=fresh(); put(dz,0x5384,1,2); dz[0x5dde]|=1;
        assert(!progress(catalog()[idx("LA-106")],dz.data()) && progress(catalog()[idx("LA-080")],dz.data()));
        put(dz,0x5384,0,2); assert(progress(catalog()[idx("LA-106")],dz.data()));
        // Dungeon Cartographers: room bitmaps from a real save (Tail Cave 27 of 29, Bottle Grotto 30 of 32)
        Save cg=fresh(); put(cg,0xe8,0x0e197d7d4e406060ULL); put(cg,0x108,0x3c7e5a427e247e00ULL);
        assert(progress(catalog()[idx("LA-107")],cg.data())==27 && catalog()[idx("LA-107")].target==29);
        assert(progress(catalog()[idx("LA-108")],cg.data())==30 && catalog()[idx("LA-108")].target==32);
        cg[0x10c]|=0x18; assert(progress(catalog()[idx("LA-108")],cg.data())==32);  // 05D and 05E entered
        for (const char *id : {"LA-107","LA-108","LA-109","LA-110","LA-111","LA-112","LA-113","LA-114","LA-115"})
            assert(__builtin_popcountll(catalog()[idx(id)].mask)==(int)catalog()[idx(id)].target);
    }
    // Either fishing flag awards First Catch. The adjacent Rapids flag is a separate rule.
    Tracker activities; assert(activities.open(path + "-activities"));
    Save event_save = fresh();
    activities.sample(event_save.data(), event_save.size());
    event_save[0x5dee] = 0x20;
    got = activities.sample(event_save.data(), event_save.size());
    assert(got.size() == 1 && has(got, "LA-075"));
    event_save[0x5dee] |= 0x10;
    assert(activities.sample(event_save.data(), event_save.size()).empty());
    event_save[0x5de8] = 0x40;
    got = activities.sample(event_save.data(), event_save.size());
    assert(got.size() == 1 && has(got, "LA-079"));
    {   // One-time import: the first save opened is credited at once (no popups); other saves never import; reset
        // arms it again.
        std::string ip=path+".import"; remove(ip.c_str());
        Tracker im; assert(im.open(ip) && !im.imported());
        const size_t s1=idx("LA-017"), s20=idx("LA-021"), s40=idx("LA-025");
        Save a=fresh(); put(a,0x5548,(1ULL<<20)-1);  // 20 shells
        assert(im.sample(a.data(),a.size()).empty());
        assert(im.imported() && im.unlocked(s1) && im.unlocked(s20) && !im.unlocked(s40));
        Save b=fresh(); b[8]=2; put(b,0x5548,(1ULL<<40)-1);  // another playthrough with 40 shells: not imported
        assert(im.sample(b.data(),b.size()).empty() && !im.unlocked(s40));
        Tracker again; assert(again.open(ip) && again.imported() && again.unlocked(s20) && !again.unlocked(s40));
        assert(again.reset() && !again.imported() && !again.unlocked(s20));
        assert(again.sample(b.data(),b.size()).empty() && again.unlocked(s40) && again.unlocked(s20));
        Tracker last; assert(last.open(ip) && last.imported() && last.unlocked(s20));
        // Reset while a save is open: held until the next load, then that save is imported.
        assert(last.sample(b.data(),b.size()).empty());
        last.hold_import(true); assert(last.reset());
        last.baseline(); assert(last.sample(b.data(),b.size()).empty() && !last.imported() && !last.unlocked(s40));
        last.hold_import(false); last.baseline();
        assert(last.sample(b.data(),b.size()).empty() && last.imported() && last.unlocked(s40));
        remove(ip.c_str());
    }
    puts("Achievement tests passed: import, reset, thresholds, deduplication, reloads, persistence, masks and I/O errors.");
}
