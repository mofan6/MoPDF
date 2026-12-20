from pathlib import Path
import math
from reportlab.pdfgen import canvas
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfbase import pdfmetrics
from reportlab.lib.colors import HexColor
from pypdf import PdfReader
for n in ['M','B','S']:
 pdfmetrics.registerFont(TTFont(n,str(Path(__file__).resolve().parents[1]/'gfx/HarmonyOS_Sans_SC_Medium.ttf')))
w,h=640,784
target=Path(__file__).with_name('MoPDF-Guide.pdf')
c=canvas.Canvas(str(target),pagesize=(w,h),initialFontName='M',invariant=1)
c.setTitle('MoPDF 阅读指南')
c.setAuthor('MoPDF')
def txt(x,y,t,size=12,col='213531',f='M',right=False):
 c.setFillColor(HexColor('#'+col)); c.setFont(f,size)
 if right:c.drawRightString(x,h-y,t)
 else:c.drawString(x,h-y,t)
def box(x,y,width,height,r,col):
 c.setFillColor(HexColor('#'+col)); c.roundRect(x,h-y-height,width,height,r,fill=1,stroke=0)
def line(x,y,width,col='DEE6E1'):
 c.setStrokeColor(HexColor('#'+col)); c.setLineWidth(.65);c.line(x,h-y,x+width,h-y)
def page(i,title,en,sub):
 c.bookmarkPage('p'+str(i));c.addOutlineEntry(title,'p'+str(i))
 box(0,0,w,214,0,'164947')
 c.saveState()
 c.setFillColor(HexColor('#EFB77C'));c.circle(534,h-84,23,stroke=0,fill=1)
 for k,col in enumerate(['31685F','2B6057','20574F','164947']):
  c.setFillColor(HexColor('#'+col))
  p=c.beginPath();p.moveTo(282,h-210)
  for v in range(63):
   x=279+v*6;z=(x-279)/380
   y=212-z*(105-19*k+28*math.sin(z*15+k*3)+12*math.sin(z*31+k)+4*math.cos(v*1.25))
   p.lineTo(x,h-y)
  p.lineTo(660,h-214);p.lineTo(282,h-214);p.close()
  c.drawPath(p,fill=1,stroke=0)
 c.restoreState()
 box(45,33,29,29,8,'398779')
 txt(51,55,'M',19,'FFFFFF','S'); txt(84,55,'MoPDF',19,'FFFFFF','S')
 txt(592,55,'0'+str(i)+'   /   03',12,'DBE9E2','S',True)
 txt(46,102,en,11,'BEDBCF','S')
 txt(44,150,title,34,'FFFFFF','B')
 txt(46,184,sub,13,'E0EDE4')
 line(46,726,548);txt(46,752,'MoPDF   /   Windows',10,'627771','S')
 txt(594,752,'阅读指南     •     '+str(i),10,'627771','M',True)
def item(i,t,s):
 y=258+113*i
 key='part'+str(c.getPageNumber())+'-'+str(i)
 c.bookmarkPage(key,fit='XYZ',left=0,top=h-y+30,zoom=0)
 c.addOutlineEntry(t,key,level=1)
 box(46,y-11,44,44,12,['E2EEEB','E2F6F4','FFF0E6','E9F1EA'][i])
 txt(58,y+17,'0'+str(i+1),16,['216855','137970','C95B29','216855'][i],'S')
 txt(110,y+7,t,17,'17352F','B')
 for z,line1 in enumerate(s):txt(110,y+35+z*21,line1,12.5,'425F56')
 if i<3:line(111,y+79,483)
page(1,'从这里开始阅读','GETTING STARTED','打开文档，选择适合屏幕的布局，再回到上次读到的那一页。')
item(0,'打开文件',['把 PDF、EPUB 或漫画文件拖进窗口，也可以按 Ctrl + O 选择文档。','每个文档都有独立的标签页，按 Ctrl + Tab 可以切换。'])
item(1,'让文字更好读',['点击工具栏的缩放百分比，选择适合整页、适合宽度或自定义比例。','按 F11 进入全屏阅读，按 Esc 退出。'])
item(2,'找到具体内容',['按 Ctrl + F 搜索正文，按 F3 跳转到下一处结果。','按 F12 显示文档目录，点击章节标题跳转，点击箭头展开子章节。'])
item(3,'整理常用文档',['在主页点“书架”，批量添加文件或文件夹，也可以直接拖入。','链接可以分组和排序。从书架移除链接时，原文件会保留在电脑上。'])
c.showPage()
page(2,'常用快捷键','KEYBOARD SHORTCUTS','按 Ctrl + K 打开设置，切换主题配色、明暗模式和阅读偏好。')
shortcuts=[
 ('Ctrl + O','打开文件'),('Ctrl + W','关闭当前文档'),
 ('Ctrl + E','打开书架，管理常用文件和文件夹'),
 ('Ctrl + B','收藏当前页'),('Ctrl + Shift + B','显示或隐藏收藏夹'),
 ('Ctrl + G','跳转到指定页'),('Ctrl + F','查找文本'),
 ('Ctrl + 0   /   Ctrl + 2','整页显示  /  适应宽度'),
 ('F8   /   F12','显示或隐藏工具栏  /  书签目录'),
 ('F11','切换全屏阅读'),('Shift + I','反转文档颜色'),
 ('Ctrl + Shift + S','保存批注'),
]
step=468/len(shortcuts)
for i,(k,t) in enumerate(shortcuts):
 y=234+step*(i+.5)
 box(46,y-15,158,30,7,'E7F1EE');txt(58,y+5,k,13,'266259','S');txt(230,y+5,t,13)
 if i+1<len(shortcuts):line(230,y+step/2,362)
c.showPage()
page(3,'定制阅读体验','READING PREFERENCES','界面主题和文档颜色可以分别调整。')
item(0,'切换主题',['按 Ctrl + K 选择主题。点击月亮或太阳，切换同一主题的明暗模式。','按 Shift + I 反转文档颜色。再次按下可恢复原色。'])
item(1,'高亮和批注',['选中 PDF 中的一段文字后按 A 添加高亮。','按 Ctrl + Shift + S 保存批注。重要文件建议先保留原件。'])
item(2,'管理阅读记录',['在主页的“阅读设置”中，可以关闭记录已打开文件的选项。','隐藏最近列表只会改变显示状态，已保存的记录仍会保留。'])
item(3,'使用便携版',['解压后直接打开 MoPDF.exe。默认在“文档”下的 MoPDF 文件夹保存设置。','如需迁移设置，请先退出程序，再复制 MoPDF-settings.txt。'])
c.showPage();c.save()
r=PdfReader(target)
assert len(r.pages)==3
assert all(k in r.pages[1].extract_text() for k in ('Ctrl + E','Ctrl + Shift + B','显示或隐藏收藏夹'))
for p in r.pages:print(p.extract_text()[:75])

