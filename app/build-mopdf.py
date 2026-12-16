"""Build the native Windows reader with MSVC and Python 3.10+."""
from pathlib import Path
import os,xml.etree.ElementTree as ET,concurrent.futures as futures,subprocess as sp,sys,hashlib,threading,time
src=Path(__file__).resolve().parent
os.chdir(src/'vs2022')
import argparse
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--arch',choices=['x86','x64','arm64'],default='x64')
parser.add_argument('--rebuild',action='store_true')
args=parser.parse_args()
arch=args.arch
platform={'x64':'x64','x86':'Win32','arm64':'ARM64'}[arch]
out=Path('../out')/('mopdf' if arch=='x64' else 'mopdf-'+arch)
out.mkdir(parents=True,exist_ok=True)
tools=Path(os.environ.get('MOPDF_MSVC_ROOT',src.parent/'msvc'))
if (tools/'VC').exists() and not os.environ.get('VCToolsInstallDir'):
    vc=max((tools/'VC/Tools/MSVC').iterdir())
    sdk=tools/'Windows Kits/10'
    v=max((sdk/'Include').iterdir()).name
    os.environ['PATH']=str(vc/'bin/Hostx64'/arch)+';'+str(sdk/'bin'/v/'x64')+';'+os.environ['PATH']
    os.environ['INCLUDE']=';'.join(map(str,[vc/'include',vc/'atlmfc/include']+[sdk/'Include'/v/n for n in ['ucrt','shared','um','winrt','cppwinrt']]))
    os.environ['LIB']=';'.join(map(str,[vc/'lib'/arch,sdk/'Lib'/v/'um'/arch,sdk/'Lib'/v/'ucrt'/arch]))
elif os.environ.get('VSCMD_ARG_TGT_ARCH','').lower()!=arch:
    sys.exit(f'Use a VS Developer Command Prompt targeting {arch} (vcvarsall.bat) or set MOPDF_MSVC_ROOT.')
def active(i):
    return not i.get('Condition') or ("Release|"+platform+"'") in i.get('Condition')
def opts(i,key):
    return [e for e in (i.findtext(key) or '').split(';') if e and not e.startswith('%(')]
def run(cmd):
    c=sp.run(cmd,stdout=sp.PIPE,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
    s=c.stdout.decode('utf8','replace')
    if c.returncode:
        print((' '.join(cmd) if not isinstance(cmd,str) else cmd)[-240:],s[:2600],flush=True)
        return False
    return True
headers=max(f.stat().st_mtime for f in (src/'src').rglob('*') if f.suffix in ('.h','.hpp'))
sourceHeaders={'MoPDF':headers,'utils':headers}
homeHeaders=max(f.stat().st_mtime for f in (src/'src').glob('Mo*.inl'))
def make(job):
    f,obj,cmd=job
    if obj.is_file() and obj.stat().st_mtime>sourceHeaders.get(obj.parent.name,0) and obj.stat().st_mtime>max(f.stat().st_mtime,homeHeaders if f.name in ('HomePage.cpp','MoPDF.cpp') else 0) and not args.rebuild: return True
    good=run(cmd)
    if not good:obj.unlink(missing_ok=True)
    return good
jobs=[];groups={};libs=[]
for name in 'zlib dav1d libdjvu libwebp libheif unrar unarrlib chm mupdf-libs mupdf utils MoPDF'.split():
    project=ET.fromstring(Path(name+'.vcxproj').read_text(encoding='utf-8-sig').replace(' xmlns="http://schemas.microsoft.com/developer/msbuild/2003"',''))
    cfg=next(i for i in project.findall('ItemDefinitionGroup') if active(i))
    cc=cfg.find('ClCompile')
    uni=any(i.findtext('CharacterSet')=='Unicode' and active(i) for i in project.findall('PropertyGroup'))
    defs=opts(cc,'PreprocessorDefinitions')+(['_UNICODE','UNICODE'] if uni else ['_MBCS'])
    common=['/D'+d for d in defs]+['/I'+d for d in opts(cc,'AdditionalIncludeDirectories')]
    flags=['cl.exe','/nologo','/c','/MT','/O2' if name in ('MoPDF','utils','mupdf') else '/O1','/Oi','/Gy','/GF','/Gw','/bigobj','/GR' if name=='libheif' else '/GR-','/utf-8','/w','/Zc:inline']+common
    if cc.findtext('ExceptionHandling')=='Sync' or '/EHsc' in (cc.findtext('AdditionalOptions') or ''):flags+=['/EHsc']
    if cc.findtext('LanguageStandard')=='stdcpplatest':flags+=['/std:c++latest']
    objdir=out/name
    objdir.mkdir(exist_ok=True)
    objs=[]
    for item in project.findall('ItemGroup/ClCompile')+project.findall('ItemGroup/CustomBuild'):
        if any(active(x) and x.text=='true' for x in item.findall('ExcludedFromBuild')):continue
        f=Path(item.attrib['Include'])
        if item.tag=='ClCompile':
            obj=objdir/(f.stem+'_'+hashlib.sha1(str(f).encode()).hexdigest()[:7]+'.obj')
            cmd=flags+['/Fo'+str(obj),str(f)]
        else:
            cmd=next((x.text for x in item.findall('Command') if active(x)),None)
            if not cmd:continue
            cmd=cmd.replace('$(IntDir)',str(objdir)).replace('%(Filename)',f.stem).replace('%(Identity)',str(f))
            obj=objdir/(f.stem+('_asm' if '_asm.obj' in cmd else '')+'.obj')
        assert f.exists(),f
        jobs.append((f,obj,cmd));objs.append(obj)
    groups[name]=objs
    if name=='MoPDF':
        res=out/'MoPDF.res'
        rc=['rc.exe','/nologo','/fo',str(res),]+([] if arch=='x86' else ['/d_WIN64'])+common+['../src/MoPDF.rc']
        link=cfg.find('Link')
        ld=[lib for lib in opts(link,'AdditionalDependencies') if lib!='delayimp.lib']+['/libpath:'+x for x in opts(link,'AdditionalLibraryDirectories')]
print(arch,'Release |',len(jobs),'inputs',flush=True)
begin=time.time()
with futures.ThreadPoolExecutor(max_workers=min(12,os.cpu_count() or 4)) as pool:
    tasks=[pool.submit(make,job) for job in jobs]
    errors=0
    for count,task in enumerate(futures.as_completed(tasks)):
        if not task.result():errors+=1
        if count%150==0:print(count,round(time.time()-begin,2),flush=True)
        if errors>=10:
            for t in tasks:t.cancel()
            break
if errors:sys.exit(1)
if not run(rc):sys.exit(1)
for name,objs in groups.items():
    if name=='MoPDF':break
    lib=out/(name+'.lib')
    if not lib.exists() or any(obj.stat().st_mtime>lib.stat().st_mtime for obj in objs):
        rsp=out/(name+'.rsp')
        rsp.write_text('\n'.join(map(str,objs)))
        if not run(['lib.exe','/nologo','/out:'+str(lib),'@'+str(rsp)]):sys.exit(1)
    libs.append(lib)
rsp=out/'app.rsp'
rsp.write_text('\n'.join(map(str,groups['MoPDF']+libs+[res])))
exe=out/'MoPDF.exe'
if not run(['link.exe','/nologo','/manifest:no','/incremental:no','/OPT:REF','/OPT:ICF','/DYNAMICBASE','/NXCOMPAT',*(['/HIGHENTROPYVA'] if arch!='x86' else ['/LARGEADDRESSAWARE']),'/MACHINE:'+arch,'/SUBSYSTEM:WINDOWS','/ENTRY:WinMainCRTStartup','/OUT:'+str(exe),'@'+str(rsp)]+ld+'kernel32.lib user32.lib gdi32.lib winspool.lib comdlg32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib odbc32.lib odbccp32.lib'.split()):sys.exit(1)
print(exe.resolve(),exe.stat().st_size,round(time.time()-begin,1))

