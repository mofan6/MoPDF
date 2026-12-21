"""Build the native Windows reader with MSVC and Python 3.10+."""
from pathlib import Path
import os,xml.etree.ElementTree as ET,concurrent.futures as futures,subprocess as sp,sys,hashlib,time
import lzma, struct, zlib
src=Path(__file__).resolve().parent
os.chdir(src/'vs2022')
import argparse
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--arch',choices=['x86','x64','arm64'],default='x64')
parser.add_argument('--rebuild',action='store_true')
checks=parser.add_mutually_exclusive_group()
checks.add_argument('--test',action='store_true',help='Build and run the utility tests')
checks.add_argument('--test-reader',action='store_true',help='Build and run the reader regression tests')
args=parser.parse_args()
testing=args.test or args.test_reader
arch=args.arch
platform={'x64':'x64','x86':'Win32','arm64':'ARM64'}[arch]
out=Path('../out')/('mopdf' if arch=='x64' else 'mopdf-'+arch)
if args.test:out=Path('../out')/('tests-'+arch)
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

def lzsa_stream(data):
    blob = lzma.compress(data, format=lzma.FORMAT_ALONE)
    return b'\0' + blob[:5] + blob[13:]

def packed(path, data, *, document_font=False):
    # Keep the startup face on fast deflate. Split multi-MiB fonts into eight
    # independent streams decoded directly into the final buffer by ZipUtil.
    blocks = 8 if len(data) >= 4 << 20 else 1
    dense = document_font and blocks > 1
    tag = (b'MoL2' if dense else b'MoZ2') if blocks > 1 else b'MoZ1'
    header = tag + struct.pack('<I', len(data))
    old = path.read_bytes() if path.exists() else b''
    if old.startswith(header):
        try:
            pos = len(header)
            lengths = [len(old)-pos]
            if blocks > 1:
                lengths = struct.unpack_from('<8I', old, pos)
                pos += 32
            for i, length in enumerate(lengths):
                stream = old[pos:pos+length]
                pos += length
                if dense:
                    plain = lzma.decompress(stream[1:6] + b'\xff' * 8 + stream[6:], format=lzma.FORMAT_ALONE, memlimit=32 << 20)
                else:
                    plain = zlib.decompress(stream)
                if plain != data[i*len(data)//blocks:(i+1)*len(data)//blocks]:
                    break
            else:
                if pos == len(old):
                    return path
        except (lzma.LZMAError, zlib.error, struct.error):
            pass
    chunks = []
    for i in range(blocks):
        piece = data[i*len(data)//blocks:(i+1)*len(data)//blocks]
        chunks.append(lzsa_stream(piece) if dense else zlib.compress(piece, 9))
    if blocks > 1:
        header += struct.pack('<8I', *map(len, chunks))
    path.write_bytes(header + b''.join(chunks))
    return path

def pack_translations(path):
    # Transpose the source table once. Keep the keys once and only decompress
    # the active language. Reuse the reader's checksummed LzSA container.
    rows = []
    codes = set()
    for line in (src/'translations/translations-good.txt').read_bytes().splitlines()[2:]:
        if not line:
            continue
        code, value = line.split(b':', 1)
        if not code:
            rows.append({b'en': value})
        elif code in rows[-1]:
            raise ValueError(f'Duplicate language {code!r} for {rows[-1][b"en"]!r}')
        else:
            rows[-1][code] = value
            codes.add(code)
    header = bytearray(struct.pack('<4sI', b'LzSA', 1 + len(codes)))
    body = bytearray()
    for code in [b'en', *sorted(codes)]:
        data = b'\n'.join(row.get(code, b'') for row in rows)
        blob = lzsa_stream(data)
        header += struct.pack('<IIIIQ', 25+len(code), len(blob), len(data), zlib.crc32(data), 0) + code + b'\0'
        body += blob
    path.write_bytes(header + struct.pack('<I', zlib.crc32(header)) + body)

def pack_pdfium(path, dll):
    # LzSA already supports the reversible x86 branch transform. ARM64 uses
    # plain LZMA. Store the five decoder properties alongside the raw stream.
    x86 = arch in ('x86', 'x64')
    filters = [{'id': lzma.FILTER_X86}] if x86 else []
    filters.append({'id': lzma.FILTER_LZMA1, 'dict_size': 8 << 20, 'lc': 3, 'lp': 0, 'pb': 2})
    props = struct.pack('<BI', (2 * 5 + 0) * 9 + 3, 8 << 20)
    header = struct.pack('<I', len(dll)) + hashlib.sha256(dll).digest() + bytes([x86]) + props
    if path.exists():
        cached = path.read_bytes()
        if cached.startswith(header):
            try:
                if lzma.decompress(cached[len(header):], format=lzma.FORMAT_RAW, filters=filters) == dll:
                    return
            except lzma.LZMAError:
                pass
    path.write_bytes(header + lzma.compress(dll, format=lzma.FORMAT_RAW, filters=filters))

def prepare_pdfium():
    # Distribution wheels provide PDFium's native library and its license bundle.
    # Never install the Python package or execute code from the archive.
    import urllib.request, zipfile
    packages = {
        'x64': ('win_amd64', '74d1bace34fb01c660d0b64344d5a4b7d276942b7c6623c88ab59ea21c5acfbd'),
        'x86': ('win32', '4cfc5ae26b600f92c5be0a0dccb949c10bd8bd3c93e440b75a362f9c1453fd93'),
        'arm64': ('win_arm64', 'a20398367f188eb817be156bfd00077dcb5f8ad06c093849f3fa70b8087b4a87'),
    }
    tag, expected = packages[arch]
    wheel = out / f'pypdfium2-5.15.2-py3-none-{tag}.whl'
    if not wheel.is_file():
        url = f'https://files.pythonhosted.org/packages/py3/p/pypdfium2/{wheel.name}'
        print(f'Fetching {wheel.name}', flush=True)
        with urllib.request.urlopen(url, timeout=60) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != expected:
            sys.exit('PDFium download did not match the pinned SHA-256')
        wheel.write_bytes(data)
    if hashlib.sha256(wheel.read_bytes()).hexdigest() != expected:
        sys.exit(f'Invalid SHA-256 for {wheel}')
    with zipfile.ZipFile(wheel) as archive:
        pack_pdfium(out / 'pdfium.lz', archive.read('pypdfium2_raw/pdfium.dll'))
        notices = [(src/'MoPDF-NOTICES.txt').read_bytes(), b'PDFium (pypdfium2 5.15.2)']
        for name in sorted(archive.namelist()):
            if '/licenses/BUILD_LICENSES/' in name:
                notices.extend([name.split('BUILD_LICENSES/')[1].encode(), archive.read(name)])
        packed(out / 'reader-notices.z', b'\r\n\r\n'.join(notices))

headers=max(f.stat().st_mtime for f in (src/'src').rglob('*') if f.suffix in ('.h','.hpp'))
sourceHeaders={'MoPDF':headers,'utils':headers,'test_util':headers}
homeHeaders=max(f.stat().st_mtime for f in (src/'src').glob('Mo*.inl'))
def make(job):
    f,obj,cmd=job
    usesInlines = f.name in ('HomePage.cpp','MoPDF.cpp','Print.cpp','EngineMupdf.cpp','EngineMuPDF.cpp','FzImgReader.cpp')
    modified = max(f.stat().st_mtime, sourceHeaders.get(obj.parent.name,0), homeHeaders if usesInlines else 0, buildScriptTime)
    if not args.rebuild and obj.is_file() and obj.stat().st_mtime > modified: return True
    good=run(cmd)
    if not good:obj.unlink(missing_ok=True)
    return good
buildScriptTime = (src/'build-mopdf.py').stat().st_mtime
jobs=[];groups={};libs=[]
target='test_util' if args.test else 'MoPDF'
projects=[] if args.test else 'zlib dav1d libdjvu libwebp libheif unrar unarrlib chm mupdf-libs mupdf utils'.split()
for name in [*projects,target]:
    project=ET.fromstring(Path(name+'.vcxproj').read_text(encoding='utf-8-sig').replace(' xmlns="http://schemas.microsoft.com/developer/msbuild/2003"',''))
    cfg=next(i for i in project.findall('ItemDefinitionGroup') if active(i))
    cc=cfg.find('ClCompile')
    uni=any(i.findtext('CharacterSet')=='Unicode' and active(i) for i in project.findall('PropertyGroup'))
    defs=opts(cc,'PreprocessorDefinitions')+(['_UNICODE','UNICODE'] if uni else ['_MBCS'])
    common=['/D'+d for d in defs]+['/I'+d for d in opts(cc,'AdditionalIncludeDirectories')]
    flags=['cl.exe','/nologo','/c','/MT','/O2' if name in ('mupdf','zlib') else '/O1','/Oi','/Gy','/GF','/Gw','/bigobj','/GR' if name=='libheif' else '/GR-','/utf-8','/w','/Zc:inline']+common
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
            extra=[]
            if name=='mupdf' and f.name=='noto.c':
                extra=['/DMOPDF_PACKED_FONTS']
            cmd=flags+extra+['/Fo'+str(obj),str(f)]
        else:
            cmd=next((x.text for x in item.findall('Command') if active(x)),None)
            if not cmd:continue
            stem=f.stem
            if name=='mupdf' and f.suffix.lower() in ('.ttf','.otf','.cff'):
                f=packed(objdir/(f.name+'.z'), f.read_bytes(), document_font=True)
            cmd=cmd.replace('$(IntDir)',str(objdir)).replace('%(Filename)',stem).replace('%(Identity)',str(f))
            obj=objdir/(stem+('_asm' if '_asm.obj' in cmd else '')+'.obj')
        assert f.exists(),f
        jobs.append((f,obj,cmd));objs.append(obj)
    groups[name]=objs
    if name==target:
        if args.test_reader:
            f=Path('../src/testcode/ReaderRegression.cpp')
            obj=objdir/'ReaderRegression.obj'
            jobs.append((f,obj,flags+['/I../src','/Fo'+str(obj),str(f)]))
            objs.append(obj)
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
if not args.test:
    prepare_pdfium()
    packed(out/'reader-font.z', (src/'gfx/HarmonyOS_Sans_SC_Medium.ttf').read_bytes())
    pack_translations(out/'reader-translations.z')
    rc[1:1] = ['/dMOPDF_PDFIUM', '/I'+str(out)]
    if not run(rc):sys.exit(1)
for name,objs in groups.items():
    if name==target:break
    lib=out/(name+'.lib')
    if not lib.exists() or any(obj.stat().st_mtime>lib.stat().st_mtime for obj in objs):
        rsp=out/(name+'.rsp')
        rsp.write_text('\n'.join(map(str,objs)))
        if not run(['lib.exe','/nologo','/out:'+str(lib),'@'+str(rsp)]):sys.exit(1)
    libs.append(lib)
objects=groups[target]
if args.test_reader:
    out=Path('../out')/('tests-'+arch)
    out.mkdir(parents=True,exist_ok=True)
    target='reader_tests'
rsp=out/('reader.rsp' if args.test_reader else 'app.rsp')
rsp.write_text('\n'.join(map(str,objects+libs+([] if args.test else [res]))))
exe=out/(target+'.exe')
entry=['/SUBSYSTEM:CONSOLE'] if testing else ['/SUBSYSTEM:WINDOWS','/ENTRY:WinMainCRTStartup']
if not run(['link.exe','/nologo','/manifest:no','/incremental:no','/OPT:REF','/OPT:ICF','/DYNAMICBASE','/NXCOMPAT',*(['/HIGHENTROPYVA'] if arch!='x86' else ['/LARGEADDRESSAWARE']),'/MACHINE:'+arch,*entry,'/OUT:'+str(exe),'@'+str(rsp)]+ld+'kernel32.lib user32.lib gdi32.lib winspool.lib comdlg32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib odbc32.lib odbccp32.lib'.split()):sys.exit(1)
# Check the final GUI binary. A console test can discard UI code at link
# time, hiding static imports that would stop Windows 7 before WinMain.
if not testing and arch in ('x86', 'x64'):
    imports = sp.check_output(['link.exe', '/dump', '/nologo', '/imports', str(exe)],
                              creationflags=sp.CREATE_NO_WINDOW)
    optional = {b'getdpiforwindow', b'dcomp.dll', b'dcompositioncreatedevice'}
    incompatible = optional.intersection(imports.lower().split())
    if incompatible:
        sys.exit('Windows 7 startup requires dynamic loading of: ' + ', '.join(sorted(s.decode() for s in incompatible)))
if testing:
    result=sp.run([str(exe)],stdout=sp.PIPE,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
    print(result.stdout.decode('utf8','replace').rstrip())
    sys.exit(result.returncode)
print(exe.resolve(),exe.stat().st_size,round(time.time()-begin,1))

