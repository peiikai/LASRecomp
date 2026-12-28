"""Exercise the production C build scheduler with tiny generated programs and a real compiler.

Only process launching/resource lookup are bridged to Python. Generation, cancellation,
receipts, repair, linking and publication run through runtime/gamebuild.c and the real cache.
No game assets or downloaded toolchains are needed (CC/CXX default to clang/clang++).
"""
import ctypes as ct
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
MINIZ = ROOT/'build/miniz'  # (gamebuild.c's iOS kit code links runtime/zipfile.c: miniz, tools/fetch_miniz.sh)
if not (MINIZ/'.fetched').exists():
    subprocess.run(['bash', str(ROOT/'tools/fetch_miniz.sh')], check=True)
BRIDGE = r'''
#include "platform.h"
#include <chrono>
#include <thread>
#include <filesystem>
#include <string>
#include <cstdio>
static std::string root;
static intptr_t (*start_cb)(const char *const *, const char *, bool);
static int (*wait_cb)(intptr_t, bool);
static void (*kill_cb)(intptr_t);
extern "C" void test_init(const char *r, intptr_t (*s)(const char *const *,const char *,bool),
                          int (*w)(intptr_t,bool), void (*k)(intptr_t)) { root=r;start_cb=s;wait_cb=w;kill_cb=k; }
extern "C" bool rt_resource(const char *,const char *dev,char *out,size_t n) {
    if(!dev)return false;
    std::string p=root+"/"+dev;
    return std::filesystem::exists(std::filesystem::u8path(p)) && snprintf(out,n,"%s",p.c_str())<(int)n;
}
extern "C" bool rt_dev_mode() { return false; }
extern "C" const char *rt_data_root() { return root.c_str(); }  // (the iOS kit cache; unused by GAMEBUILD_HOST)
extern "C" bool plat_remove_tree(const char *d) { std::error_code ec; std::filesystem::remove_all(std::filesystem::u8path(d), ec); return !ec; }
extern "C" uint64_t plat_now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
extern "C" void plat_sleep_until_ns(uint64_t t) { auto now=plat_now_ns(); if(t>now)std::this_thread::sleep_for(std::chrono::nanoseconds(t-now)); }
extern "C" intptr_t plat_spawn(const char *const *a,const char *l,bool append) { return start_cb(a,l,append); }
extern "C" intptr_t plat_spawn_no_cfg(const char *const *a,const char *l,bool append,unsigned long *e,unsigned long *ss) { if(e)*e=0; if(ss)*ss=0; return start_cb(a,l,append); }
extern "C" int plat_proc_wait(intptr_t p,bool block) { return wait_cb(p,block); }
extern "C" void plat_proc_kill(intptr_t p) { kill_cb(p); }
'''
GENERATOR = r'''
import pathlib,sys,time
name,source,base,out=sys.argv[1:5]
out=pathlib.Path(out);out.mkdir(parents=True,exist_ok=True)
for i in range(3):
    (out/f'{name}_{i:03}.c').write_text(f'int {name}_{i:03}(void) {{ return {i}; }}\n')
    print(f'{name}: progress {i+1}/3 files {i+1}',file=sys.stderr,flush=True)
    time.sleep(.03)
(out/f'{name}_table.c').write_text(f'int {name}_table(void) {{ return 3; }}\n')
'''

# A made-up game code library (ELF) with the function tables runtime/gamelib_check.h looks at. short: this many of their
# pointers have no relocation, as lld left them out on Android with exit code 0.
def elf(short):
    names=b'\0main_fn_ptrs\0sdk_fn_ptrs\0lasgame_tables.t\0'
    tables=[(names.index(b'main'),0x1000,40),(names.index(b'sdk'),0x2000,24),(names.index(b'las'),0x3000,64)]
    pointers=[a+i for _,a,n in tables for i in range(8 if n==64 else 0,n,8)]  # (the last one's first word: the ABI)
    symbols=bytes(24)+b''.join(struct.pack('<IBBHQQ',name,1,0,1,address,size) for name,address,size in tables)
    relocations=b''.join(struct.pack('<QQQ',a,1027,0x100) for a in pointers[short:])
    body=b'';sections=[bytes(64)]
    for kind,flags,data,link,entry in ((3,0,names,0,0),(2,0,symbols,1,24),(4,2,relocations,0,24)):
        sections.append(struct.pack('<IIQQQQIIQQ',0,kind,flags,0,64+len(body),len(data),link,0,8,entry));body+=data
    header=b'\x7fELF\2\1\1'+bytes(9)+struct.pack('<HHIQQQIHHHHHH',3,183,1,0,0,64+len(body),0,64,0,0,64,len(sections),1)
    return header+body+b''.join(sections)

with tempfile.TemporaryDirectory() as temporary:
    tmp = Path(temporary).resolve()
    resources, game = tmp/'resources', tmp/'game'
    (resources/'runtime/hle').mkdir(parents=True)
    (resources/'tools').mkdir()
    (resources/'build').mkdir()
    (game/'exefs').mkdir(parents=True)
    for name in ('cpu.h','simd.h','simd_fp.h','gamelib.h'):
        (resources/'runtime'/name).write_text('/* fixture header */\n')
    (resources/'tools/gamelib_entry.c').write_text('int cache_entry(void) { return 0; }\n')
    (resources/'runtime/hle/hle_symbols.txt').write_text('fixture\n')
    main = b'NSO0' + bytes(0x3c) + bytes.fromhex('0123456789abcdef') + bytes(0x18) + b'fixture main'  # (the build ID: the library id)
    (game/'exefs/main').write_bytes(main)
    (game/'exefs/sdk').write_bytes(b'fixture sdk')
    generator = tmp/'generator.py'; generator.write_text(GENERATOR)
    cc = shlex.split(os.environ.get('CC','clang'))
    cxx = shlex.split(os.environ.get('CXX','clang++'))
    compiler = shutil.which(cc[0]); assert compiler
    relocated = tmp/'relocated'/Path(compiler).name
    # The native helper receives its normal argv; the process bridge invokes the fixture script.
    os.environ['LARECOMP_GEN'] = str(generator)
    os.environ['LARECOMP_CC'] = compiler
    if os.name == 'nt':
        stub=tmp/'stub.c'; stub.write_text('int fixture_export;\n')
        subprocess.run(cc+[str(stub),'-shared','-Wl,--out-implib,'+str(resources/'build/lasrecomp.dll.a'),
                           '-o',str(tmp/'stub.dll')],check=True)
    objects=[]
    for source in ('runtime/gamebuild.c','runtime/zipfile.c',str(MINIZ/'miniz.c')):
        obj=tmp/(Path(source).stem+'.o'); objects.append(str(obj))
        subprocess.run(cc+['-std=gnu11','-fPIC','-w','-Iruntime','-I'+str(MINIZ),'-DGAMELIB_ID="cache-fixture"',
                           '-DGAMELIB_CFLAGS="-O0 -fPIC"','-DGAMELIB_SHARED="-shared"',
                           '-c',source,'-o',str(obj)],cwd=ROOT,check=True)
    bridge=tmp/'bridge.cpp'; bridge.write_text(BRIDGE)
    libfile=tmp/('scheduler.dll' if os.name=='nt' else 'scheduler.so')
    subprocess.run(cxx+['-shared','-fPIC','-pthread','-std=c++17','-Iruntime','-x','c++',str(bridge),
                        'runtime/build_cache.cpp','-x','none',*objects,'-o',str(libfile)]+
                   (['-Wl,--export-all-symbols'] if os.name=='nt' else []),cwd=ROOT,check=True)
    dll_search = os.add_dll_directory(str(Path(compiler).parent)) if os.name == 'nt' else None
    library=ct.CDLL(str(libfile))
    SPAWN=ct.CFUNCTYPE(ct.c_ssize_t,ct.POINTER(ct.c_char_p),ct.c_char_p,ct.c_bool)
    WAIT=ct.CFUNCTYPE(ct.c_int,ct.c_ssize_t,ct.c_bool)
    KILL=ct.CFUNCTYPE(None,ct.c_ssize_t)
    PROGRESS=ct.CFUNCTYPE(None,ct.c_double,ct.c_char_p)
    CANCEL=ct.CFUNCTYPE(ct.c_bool)
    class Options(ct.Structure):
        _fields_=[('progress',PROGRESS),('jobs',ct.c_int),('cancelled',CANCEL),
                  ('target',ct.c_int),('ios_kit',ct.c_void_p)]  # (GAMEBUILD_HOST, no kit)
    processes={}; launched=[]; next_id=0; fail_compile=False; fail_link=False; links=[]
    @SPAWN
    def spawn(args, log, append):
        global next_id, fail_compile, fail_link
        command=[];i=0
        while args[i]: command.append(args[i].decode()); i+=1
        launched.append(command.copy())
        # The relocated compiler has identical bytes; invoke the installed copy with its platform resources.
        if command[0] == str(relocated): command[0] = compiler
        if command[0]==str(generator): command=[sys.executable,*command]
        elif (fail_compile and '-c' in command) or (fail_link and '-c' not in command):
            fail_compile=fail_link=False
            command=[sys.executable,'-c','import sys;print("synthetic failure");sys.exit(7)']
        elif links and '-c' not in command: # (a linker that reports success whatever it wrote)
            made=tmp/'made.elf'; made.write_bytes(links.pop(0))
            command=[sys.executable,'-c','import shutil,sys;shutil.copyfile(*sys.argv[1:])',str(made),command[command.index('-o')+1]]
        stream=open(log.decode(),'ab' if append else 'wb')
        try:
            p=subprocess.Popen(command,stdout=stream,stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW if os.name=='nt' else 0,
                start_new_session=os.name!='nt')
        finally: stream.close()
        next_id+=1; processes[next_id]=p; return next_id
    @WAIT
    def wait(pid,block):
        p=processes[pid]; result=p.wait() if block else p.poll()
        if result is None:return -1
        del processes[pid];return result
    @KILL
    def kill(pid):
        p=processes.pop(pid)
        if p.poll() is None:
            if os.name=='nt': subprocess.run(['taskkill','/PID',str(p.pid),'/T','/F'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            else: os.killpg(p.pid,signal.SIGKILL)
        p.wait()
    @PROGRESS
    def progress(fraction,step): pass
    cancel_enabled=True
    work=game/'.gamebuild'
    @CANCEL
    def cancelled():
        return (cancel_enabled and (work/'main.generation').exists() and (work/'sdk.generation').exists()
                and len(list(work.glob('*.receipt')))>=2)
    options=Options(progress,1,cancelled)
    library.test_init.argtypes=[ct.c_char_p,SPAWN,WAIT,KILL]
    library.test_init(str(resources).encode(),spawn,wait,kill)
    library.gamebuild_run.argtypes=[ct.c_char_p,ct.POINTER(Options),ct.c_void_p,ct.c_size_t]
    library.gamebuild_run.restype=ct.c_bool
    why=ct.create_string_buffer(1024)
    def run():
        launched.clear();why.value=b''
        return library.gamebuild_run(str(game).encode(),ct.byref(options),why,len(why))
    def compiles(): return [a for a in launched if '-c' in a]
    def generators(): return [a for a in launched if a[0]==str(generator)]
    try:
        assert not run() and b'cancelled' in why.value,why.value
        assert (work/'in-progress').exists()
        saved=len(list(work.glob('*.receipt'))); assert 0<saved<9
        cancel_enabled=False
        assert run(),why.value
        assert not generators() and len(compiles())==10-saved
        assert not (work/'main').exists() and not (work/'sdk').exists() and not (work/'in-progress').exists()
        output=next(p for p in game.glob('lasgame.*') if p.suffix!='.id')
        before=hashlib.sha256(output.read_bytes()).digest()
        (work/'main_000.o').write_bytes(b'corrupt')
        assert run(),why.value
        assert len(compiles())==2 and len(generators())==2
        (work/'main').mkdir()
        (work/'main/main_000.c').write_text('corrupt source\n')
        assert run(),why.value
        assert len(generators())==2 and len(compiles())==1
        before=hashlib.sha256(output.read_bytes()).digest() # PE link timestamps may differ after a successful relink
        fail_link=True
        assert not run() and b'link' in why.value,why.value
        assert not (work/'in-progress').exists()
        assert hashlib.sha256(output.read_bytes()).digest()==before
        (work/'sdk_000.o').write_bytes(b'corrupt')
        fail_compile=True
        assert not run(),why.value
        assert hashlib.sha256(output.read_bytes()).digest()==before
        assert run(),why.value
        assert len(compiles())==2 and not generators()
        (game/'exefs/main').write_bytes(main+b'changed input')
        assert run(),why.value
        assert len(generators())==2 and len(compiles())==1
        relocated.parent.mkdir()
        shutil.copy(compiler, relocated) # contents/mode only; macOS system file flags are not part of the identity
        os.environ['LARECOMP_CC'] = str(relocated)
        assert run(),why.value
        assert len(generators())==2 and len(compiles())==1 # moving the same binary does not recompile every object
        (resources/'runtime/cpu.h').write_text('/* changed header */\n')
        assert run(),why.value
        assert len(generators())==2 and len(compiles())==9
        # a library with pointers missing is linked again, and never installed
        def linked(): return [a for a in launched if '-c' not in a and a[0]!=str(generator)]
        whole=elf(0)
        for short in (1,7,15): # (one pointer, the whole main table and more, every one)
            links[:]=[elf(short),whole]
            assert run(),why.value
            assert len(linked())==2 and output.read_bytes()==whole
        links[:]=[elf(5)]*3+[whole]
        assert not run() and b'link' in why.value,why.value
        assert len(linked())==3 and output.read_bytes()==whole
        links[:]=[whole]
        assert run(),why.value
        assert len(linked())==1 and len(compiles())==1 # the pieces were kept: only the entry is compiled
        print('Build scheduler: cancellation/resume, cleanup, repair, failed-build preservation, compiler relocation, invalidation and incomplete links passed')
    finally:
        for pid in list(processes): kill(pid)
        if os.name=='nt':
            import _ctypes
            _ctypes.FreeLibrary(library._handle)
            dll_search.close()
