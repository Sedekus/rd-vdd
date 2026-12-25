#include <cstdio>
#include <initializer_list>
#include <cstdint>
#include <set>
#include <map>
#include <tuple>
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winioctl.h>
#include "logic.h"
using namespace RDVDD;

int main() {
    int failed = 0;
    auto check = [&](bool ok, const char* name) {
        if (!ok) { ++failed; printf("FAIL %s\n", name); }
    };
    VIRTUAL_DISPLAY_ADD_PARAMS p{1920,1080,60,{1},"ReachRD","123"};
    auto valid = [&] { return validAdd(p, false, 0); };
    check(validSizes(CTL_CODE(FILE_DEVICE_UNKNOWN,0x800,METHOD_BUFFERED,3),56,12), "temporary ADD");
    check(VDAProtocolVersion.Minor == 1, "ABI 2.1");
    auto own = permanentMonitor();
    Options opts{};
    check(opts.count==1 && opts.seconds==3 && !opts.extra.count && !opts.name[0] && !opts.bytes, "defaults");
    check(permanentCount(0)==0 && permanentCount(10)==10 && permanentCount(11)==1, "count");
    check(period(0)==3 && period(61)==3 && period(1)==1 && period(60)==60, "timeout");
    check(validSizes(CTL_CODE(FILE_DEVICE_UNKNOWN,0x80D,METHOD_BUFFERED,3),0,0), "apply with live client");
    check(chooseRender({11,0},{22,0}).LowPart==11 && chooseRender({},{22,0}).LowPart==22,
          "explicit GPU survives a client hint");
    check(!expired(0,9000) && expired(3000,3000) && !expired(3001,3000), "only temporary expires");
    for (UINT i=0; i<limit; ++i)
        for (UINT j=0; j<i; ++j)
            check(permanentMonitor(i).MonitorGuid!=permanentMonitor(j).MonitorGuid &&
                  strcmp(permanentMonitor(i).SerialNumber,permanentMonitor(j).SerialNumber), "distinct");
    opts.extra.parse(L"987x654@60,bad,1x200@60,4294967616x200@60,1234x567@59940");
    check(opts.extra.count==2 && opts.extra.values[1].VSync==59940, "skip bad modes");
    auto custom=buildModes(initialMode({}),true,{},opts.extra);
    check(custom.values[0]==initialMode({}) && custom.values[2]==opts.extra.values[0] &&
          custom.values[4]==opts.extra.values[1], "configured modes keep preference");
    auto base = monitorEdid(own);
    auto named=monitorEdid(own,"Studio");
    check(validEdid(named.data(),128) && !memcmp(named.data()+113,"Studio",6) &&
          !memcmp(named.data(),base.data(),108), "name preserves serial and timings");
    check(validEdid(base.data(),128) && !validEdid(base.data(),127), "EDID length");
    BYTE data[256]{};
    memcpy(data,base.data(),128);
    data[126]++; data[127]--; data[128]=2; data[255]=254;
    check(validEdid(data,256) && !validEdid(data,128), "extension");
    data[10]++;
    check(!validEdid(data,256), "base checksum");
    data[10]--;
    data[150]++;
    check(!validEdid(data,256), "extension checksum");
    check(validName(L"Studio") && !validName(L"") && !validName(L"12345678901234"), "name");
    check(!memcmp(&own.MonitorGuid,"ReachRD-session1",16) &&
          !strcmp(own.SerialNumber,"0041") && !strcmp(own.DeviceName,"ReachRD"), "identity");
    check(initialMode({})==VirtualMonitorMode{1920,1080,60000}, "first timing");
    ModeHistory stored{historyVersion,own.MonitorGuid,1,{{2256,2504,60000}}};
    check(initialMode(stored)==stored.items[0], "resume last timing");
    check(updateApi(true,true,true)==UpdateApi::V2, "modern update");
    check(updateApi(false,true,true)==UpdateApi::V1, "legacy callbacks");
    check(updateApi(true,false,true)==UpdateApi::V1, "legacy update");
    check(updateApi(true,false,false)==UpdateApi::None, "description fallback");
    check(validSizes(IOCTL_OFFER_MODE,12,12) && validSizes(IOCTL_REFRESH_DESCRIPTION,12,12)
        && validSizes(IOCTL_GET_TARGET,0,12), "mode ABI");
    static_assert(sizeof(MODE_REQUEST)==12 && sizeof(VIRTUAL_DISPLAY_ADD_OUT)==12);
    check(!validAdd(p,true,1), "duplicate");
    check(!validAdd(p,false,10), "limit");
    for (auto field : {&p.Width,&p.Height,&p.RefreshRate}) {
        auto old = *field;
        *field = 0;
        check(!valid(), "zero");
        *field = UINT_MAX;
        check(!valid(), "huge");
        *field = old;
    }
    for (auto field : {p.DeviceName,p.SerialNumber}) {
        memset(field,'A',14);
        check(!valid(), "unterminated");
        field[13] = 0;
    }
    VIRTUAL_DISPLAY_ADD_PARAMS original{1920,1080,60,{1},"Other","123"};
    auto edid = monitorEdid(original);
    const BYTE header[] = {0,255,255,255,255,255,255,0,0x48,0x84,0x41,0};
    check(!memcmp(edid.data(),header,sizeof header), "RDD0041");
    check(edid.size()==128 && !edid[126], "base EDID only");
    check(edid[75]==255 && !memcmp(edid.data()+77,"123\n",4) &&
          edid[12]==1 && !edid[13] && !edid[14] && !edid[15], "serial");
    check(edid[111]==252 && !memcmp(edid.data()+113,"ReachRD\n",8), "name");
    check(edid[93]==253 && edid[95]<=60 && edid[96]>=60 && edid[21] && edid[22], "range and size");
    const BYTE timing[] = {2,58,128,24,113,56,45,64,88,44,69,0};
    check(!memcmp(edid.data()+54,timing,sizeof timing) && edid[71]==30, "1080p60");
    check(!validSizes(CTL_CODE(FILE_DEVICE_UNKNOWN,0x804,METHOD_BUFFERED,3),28,0), "removed IOCTL");
    for (int i=0;i<int(edid.size());i+=128) {
        BYTE sum = 0;
        for (int j=0;j<128;++j) sum += edid[i+j];
        check(sum == 0, "checksum");
    }
    static_assert(sizeof(p) == 56);
    check(VDAProtocolVersion.Major == 2, "permanent monitor ABI");
    check(validSizes(CTL_CODE(FILE_DEVICE_UNKNOWN,0x801,METHOD_BUFFERED,3),16,0), "temporary REMOVE");
    check(validSizes(CTL_CODE(FILE_DEVICE_UNKNOWN,0x888,METHOD_BUFFERED,3),0,0), "temporary heartbeat");
    check(modeOf(p).VSync == 60000, "Hz");
    p.RefreshRate = 59940;
    check(modeOf(p).VSync == 59940 && valid(), "mHz");
    GUID ids[limit]{};
    check(freeSlot(ids, limit, p.MonitorGuid) == 0, "first free");
    ids[3] = p.MonitorGuid;
    check(freeSlot(ids, limit, p.MonitorGuid) == limit, "duplicate after hole");
    for (UINT i = 0; i < limit; ++i) ids[i].Data1 = i + 2;
    check(freeSlot(ids, limit, p.MonitorGuid) == limit, "full");
    ids[4] = {};
    check(freeSlot(ids, 4, p.MonitorGuid) == limit, "configured capacity");
    check(freeSlot(ids, limit, p.MonitorGuid) == 4, "reuse");
    AdapterState retired{}, current{};
    retired.finish(STATUS_SUCCESS);
    check(retired.isReady() && !current.isReady(), "late adapter completion");
    current.finish(STATUS_UNSUCCESSFUL);
    check(!current.isReady(), "adapter failure");
    GUID active[limit]{}, saved[limit]{};
    saved[3] = original.MonitorGuid;
    check(connector(active,saved,limit,original.MonitorGuid)==3,"restore after restart");
    check(connector(active,saved,limit,GUID{2})==0,"preserve inactive connector");
    active[3]=saved[3];
    check(connector(active,saved,limit,original.MonitorGuid)==limit,"active duplicate");
    check(connector(active,saved,2,original.MonitorGuid)==0,"reduced capacity");
    GUID allSaved[limit]{}, idle[limit]{};
    allSaved[0]=own.MonitorGuid;
    for (UINT i=1; i<limit; ++i) allSaved[i].Data1=i;
    check(connector(idle,allSaved,limit,permanentMonitor(1).MonitorGuid)==1 &&
          connector(idle,allSaved,limit,GUID{99})==1,
          "preserve disabled permanent connector before replacing temporary mapping");
    GUID occupied[limit]{GUID{2},GUID{3}};
    GUID history[limit]{GUID{2},GUID{3},GUID{4}};
    check(connector(occupied,history,3,GUID{5})==2,"reuse inactive assignment");
    check(connector(occupied,history,2,GUID{5})==limit,"no active eviction");
    original.Width=2560;
    original.Height=1600;
    original.RefreshRate=120;
    original.DeviceName[0]='X';
    check(monitorEdid(original)==edid,"stable EDID on re-add");
    original.MonitorGuid.Data4[7]=1;
    check(monitorEdid(original)!=edid,"GUID tail distinguishes monitors");
    original.MonitorGuid.Data4[7]=0;
    auto longest=monitorEdid(p);
    BYTE total=0;
    for (auto value : longest) total+=value;
    check(!total && !memcmp(longest.data()+77,p.SerialNumber,13),"13-byte serial");
    original.SerialNumber[0]='9';
    check(monitorEdid(original)!=edid,"distinct serial");
    VirtualMonitorMode a{1732,982,60000}, b{1582,888,59940};
    auto contains = [](const auto& list, VirtualMonitorMode m) {
        return std::count_if(list.begin(),list.end(),[&](auto v) {
            return v.Width==m.Width && v.Height==m.Height && v.VSync==m.VSync;
        }) == 1;
    };
    std::map<decltype(historyName(GUID{})),ModeHistory> registry;
    GUID id{1}, other{1};
    other.Data4[7]=1;
    ModeList parsed{}, targets{};
    auto add = [&](VirtualMonitorMode requested, NTSTATUS result=STATUS_SUCCESS) {
        auto& raw = registry[historyName(id)];
        auto recent = readHistory(raw,REG_BINARY,sizeof raw,id);
        auto status = addWithHistory(id,requested,recent,true,[&](const ModeList& list) {
            parsed={};
            targets={};
            struct Input {
                UINT MonitorModeBufferInputCount, TargetModeBufferInputCount;
                VirtualMonitorMode *pMonitorModes, *pTargetModes;
            } in{0,0,parsed.values.data(),targets.values.data()};
            struct Output {
                UINT PreferredMonitorModeIdx, MonitorModeBufferOutputCount, TargetModeBufferOutputCount;
            } outModes{UINT_MAX,0,0};
            auto identity=[](auto m){return m;};
            auto query=[&](UINT capacity,NTSTATUS expected) {
                in.MonitorModeBufferInputCount=in.TargetModeBufferInputCount=capacity;
                check(list.monitorModes(in,outModes,identity)==expected,"parse status");
                check(list.targetModes(in,outModes,identity)==expected,"target status");
            };
            query(0,STATUS_SUCCESS);
            check(outModes.PreferredMonitorModeIdx==0 && outModes.MonitorModeBufferOutputCount==list.count &&
                  outModes.TargetModeBufferOutputCount==list.count,"preferred and counts");
            query(list.count-1,STATUS_BUFFER_TOO_SMALL);
            check(!parsed.values[0].Width && !targets.values[0].Width,"no partial output");
            query(list.count,STATUS_SUCCESS);
            check(parsed.values==targets.values && parsed.values==list.values,"identical lists");
            return result;
        },[&](const ModeHistory& next){raw=next;});
        check(status==result,"arrival status");
    };
    add(a);
    add(b);
    add(a);
    for (const auto& list : {parsed.values,targets.values}) {
        check(list[0].Width==a.Width && contains(list,a) && contains(list,{982,1732,60000}),"ABA first");
        check(contains(list,b) && contains(list,{888,1582,59940}),"ABA remembered pair");
    }
    check(parsed.values[2]==b,"history before derived modes");
    auto& recent=registry[historyName(id)];
    check(recent.count==2 && recent.items[0]==a && recent.items[1]==b,"move to front");
    add({901,901,75000},STATUS_UNSUCCESSFUL);
    check(contains(parsed.values,{901,901,75000}) && recent.count==2 && recent.items[0]==a,
          "square and failed arrival");
    auto invalid = [&](ModeHistory raw, ULONG type, size_t bytes) {
        check(!readHistory(raw,type,bytes,id).count,"invalid history");
    };
    invalid(recent,REG_SZ,sizeof recent);
    invalid(recent,REG_BINARY,sizeof recent-1);
    invalid(recent,REG_BINARY,sizeof recent+1);
    auto corrupt=recent;
    ++corrupt.version;
    invalid(corrupt,REG_BINARY,sizeof corrupt);
    corrupt=recent;
    corrupt.count=17;
    invalid(corrupt,REG_BINARY,sizeof corrupt);
    corrupt=recent;
    corrupt.guid=other;
    invalid(corrupt,REG_BINARY,sizeof corrupt);
    for (auto bad : {VirtualMonitorMode{0,900,60000},{UINT_MAX,900,60000},{900,0,60000},
                     {900,UINT_MAX,60000},{319,900,60000},{7681,900,60000},{900,199,60000},
                     {900,4321,60000},{900,900,0},{900,900,23999},{900,900,240001},{900,900,UINT_MAX}}) {
        corrupt=recent;
        corrupt.items[1]=bad;
        invalid(corrupt,REG_BINARY,sizeof corrupt);
    }
    id=other;
    add({1732,982,75000});
    check(!contains(parsed.values,a) && !contains(parsed.values,b),"independent GUID");
    add(a);
    check(contains(parsed.values,{1732,982,75000}),"same size different rate");
    registry[historyName(id)]=corrupt;
    add(b);
    check(parsed.values[0]==b && registry[historyName(id)].count==1,"replace corrupt history");
    registry[historyName(id)]={};
    for (DWORD i=0;i<17;++i) add({1700+i,954,59940});
    auto& full=registry[historyName(id)];
    check(full.count==16 && full.items[0].Width==1716 && full.items[15].Width==1701 &&
          !contains(full.items,{1700,954,59940}),"evict oldest");
    for (DWORD i=0;i<17;++i)
        check(contains(parsed.values,{1700+i,954,59940}) && contains(targets.values,{954,1700+i,59940}),
              "requested plus full history");
    check(contains(parsed.values,{3840,2160,60000}),"defaults after history");
    add(a);
    check(!contains(parsed.values,{1700,954,59940}),"eviction visible on next ADD");
    ModeHistory fractional{historyVersion,id,2,{{a,{1732,982,59940}}}};
    check(contains(buildModes(a,false,fractional).values,a),"SDR history deduplication");
    std::set<std::tuple<DWORD,DWORD,DWORD>> sdr;
    buildModes({1920,1080,59940},false).copyTo([&](UINT,VirtualMonitorMode m) {
        check(sdr.emplace(m.Width,m.Height,(m.VSync+499)/1000).second,"SDR rounding");
    });
    auto scaled = scaledModes(modeOf(p));
    check(scaled[0].Width == 1920 && scaled[0].VSync == 59940 &&
          scaled[3].Height == 540 && scaled[3].VSync == 119880, "scaled");
    auto maxMode = scaledModes({7680,4320,240000}).back();
    check(UINT64(maxMode.Height)*maxMode.VSync <= UINT_MAX, "hSync numerator");
    UINT emitted = 0;
    buildModes(modeOf(p),true).copyTo([&](UINT index, VirtualMonitorMode mode) {
        check(index == emitted++ && mode.Width && mode.Height && mode.VSync, "nonzero mode");
    });
    check(emitted == buildModes(modeOf(p),true).count, "mode count");
    for (DWORD rate : {59940u,60000u}) {
        std::set<std::tuple<DWORD,DWORD,DWORD>> seen;
        buildModes({1920,1080,rate},true).copyTo([&](UINT index, VirtualMonitorMode m) {
            check(seen.emplace(m.Width,m.Height,m.VSync).second, "duplicate mode");
            if (!index) check(m.Width==1920 && m.Height==1080 && m.VSync==rate,"preferred first");
        });
        for (auto m : {VirtualMonitorMode{1280,720}, {1366,768}, {1600,900}, {1920,1080},
                       {1920,1200}, {2560,1440}, {2560,1600}, {3440,1440}, {3840,2160}})
            check(seen.count({m.Width,m.Height,60000})==1, "desktop 60");
    }
    for (auto input : {VirtualMonitorMode{2256,2504,60000}, {7680,4320,60000}, {904,2316,59940}}) {
        bool rotated = false;
        UINT count = 0;
        buildModes(input,true).copyTo([&](UINT index, VirtualMonitorMode mode) {
            check(index == count++, "continuous indices");
            rotated |= mode.Width == input.Height && mode.Height == input.Width && mode.VSync == input.VSync;
        });
        check(count == buildModes(input,true).count, "rotated count");
        check(rotated == (input.Width <= 4320), "rotation within limits");
    }
    for (auto bad : {23u,241u,999u,1000u,23999u,240001u}) {
        p.RefreshRate = bad;
        check(!valid(), "refresh range");
    }
    p.RefreshRate = 240000;
    check(valid(), "maximum mHz");
    p.MonitorGuid = {};
    check(!valid(), "null GUID");
    for (auto spec : requests) {
        check(validSizes(spec.code,spec.in,spec.out), "exact");
        check(!validSizes(spec.code,spec.in+1,spec.out), "input");
        check(!validSizes(spec.code,spec.in,spec.out+1), "output");
        check(!validSizes(spec.code,spec.in-1,spec.out), "input underflow");
        check(!validSizes(spec.code,spec.in,spec.out-1), "output underflow");
    }
    check(!validSizes(0,0,0), "unknown");
    for (UINT scale : {100u, 175u, 225u, 300u, 450u}) {
        const UINT pixels = 32 * scale / 100;
        if (pixels > cursorMaxPixels) {
            ++failed;
            printf("FAIL cursor %u%%: %u px exceeds %u px\n", scale, pixels, cursorMaxPixels);
        }
    }
    printf("%d failures\n",failed);
    return failed;
}
