// Reader strings outside the upstream catalog. Language IDs follow TranslationLangs.cpp.
#include <map>
#include <string>
namespace Mo {
static const char* readerText(const char* code,const char* key){
    static const char* keys[]={"Start reading","Drop a document here","Smooth scrolling","Restore session on startup","Languages"};
    static const char* const phrases[][6]={
        {"af","Begin lees","Sleep ’n dokument hierheen of kies ’n lêer","Gladde rol","Herstel vorige sessie","Tale"},
        {"sq","Fillo leximin","Tërhiq një dokument këtu ose zgjidh një skedar","Lëvizje e butë","Rikthe seancën e fundit","Gjuhët"},
        {"ar","ابدأ القراءة","اسحب مستندًا هنا أو اختر ملفًا","تمرير سلس","استعادة الجلسة السابقة","اللغات"},
        {"am","Սկսել կարդալ","Քաշեք փաստաթուղթն այստեղ կամ ընտրեք ֆայլ","Սահուն ոլորում","Վերականգնել վերջին աշխատաշրջանը","Լեզուներ"},
        {"az","Oxumağa başla","Sənədi bura sürükləyin və ya fayl seçin","Rəvan sürüşdürmə","Son sessiyanı bərpa et","Dillər"},
        {"eu","Hasi irakurtzen","Arrastatu dokumentua hona edo hautatu fitxategia","Korritze leuna","Berrezarri azken saioa","Hizkuntzak"},
        {"by","Пачаць чытанне","Перацягніце дакумент сюды або выберыце файл","Плаўная пракрутка","Аднавіць апошні сеанс","Мовы"},
        {"bn","পড়া শুরু করুন","এখানে নথি টেনে আনুন বা ফাইল বেছে নিন","মসৃণ স্ক্রলিং","শেষ সেশন ফিরিয়ে আনুন","ভাষা"},
        {"bs","Počni čitati","Prevucite dokument ovdje ili odaberite datoteku","Glatko pomjeranje","Vrati posljednju sesiju","Jezici"},
        {"bg","Започнете да четете","Плъзнете документ тук или изберете файл","Плавно превъртане","Възстановяване на сесията","Езици"},
        {"mm","စတင်ဖတ်ရန်","စာရွက်စာတမ်းကို ဤနေရာသို့ ဆွဲထည့်ပါ သို့မဟုတ် ဖိုင်ရွေးပါ","ချောမွေ့စွာ ရွှေ့ရန်","ယခင်အပိုင်းကို ပြန်ဖွင့်ရန်","ဘာသာစကားများ"},
        {"ca","Comença a llegir","Arrossega un document aquí o tria un fitxer","Desplaçament suau","Restaura la darrera sessió","Llengües"},
        {"ca-xv","Comença a llegir","Arrossega un document ací o tria un fitxer","Desplaçament suau","Restaura l’última sessió","Llengües"},
        {"tw","開始閱讀","將文件拖曳到這裡，或從電腦選擇檔案","平滑捲動","啟動時還原上次工作階段","語言"},
        {"kw","Dalleth redya","Dray dokuments omma po dewis restren","Skrôlya smodh","Daskor an esedhek diwettha","Yethow"},
        {"co","Principià à leghje","Trascinate un ducumentu quì o sceglite un schedariu","Scurrimentu fluidu","Ristabilisce l’ultima sessione","Lingue"},
        {"hr","Počni čitati","Povucite dokument ovdje ili odaberite datoteku","Glatko pomicanje","Obnovi prethodnu sesiju","Jezici"},
        {"cz","Začít číst","Přetáhněte sem dokument nebo vyberte soubor","Plynulé posouvání","Obnovit poslední relaci","Jazyky"},
        {"dk","Begynd at læse","Træk et dokument hertil, eller vælg en fil","Jævn rulning","Gendan seneste session","Sprog"},
        {"nl","Begin met lezen","Sleep hier een document naartoe of kies een bestand","Vloeiend scrollen","Vorige sessie herstellen","Talen"},
        {"et","Alusta lugemist","Lohista dokument siia või vali fail","Sujuv kerimine","Taasta eelmine seanss","Keeled"},
        {"fo","Byrja at lesa","Drag eitt skjal higar ella vel eina fílu","Mjúk rulling","Endurreis síðstu setu","Mál"},
        {"fi","Aloita lukeminen","Vedä asiakirja tähän tai valitse tiedosto","Tasainen vieritys","Palauta edellinen istunto","Kielet"},
        {"fr","Commencer la lecture","Déposez un document ici ou choisissez un fichier","Défilement fluide","Restaurer la session précédente","Langues"},
        {"fy-nl","Begjin te lêzen","Sleep hjir in dokumint hinne of kies in bestân","Floeiend skowe","Foarige sesje weromsette","Talen"},
        {"gl","Comezar a ler","Arrastre aquí un documento ou escolla un ficheiro","Desprazamento suave","Restaurar a última sesión","Idiomas"},
        {"ka","კითხვის დაწყება","გადმოიტანეთ დოკუმენტი აქ ან აირჩიეთ ფაილი","გლუვი გადახვევა","ბოლო სესიის აღდგენა","ენები"},
        {"de","Lesen beginnen","Dokument hierher ziehen oder Datei auswählen","Sanfter Bildlauf","Letzte Sitzung wiederherstellen","Sprachen"},
        {"el","Έναρξη ανάγνωσης","Σύρετε εδώ ένα έγγραφο ή επιλέξτε ένα αρχείο","Ομαλή κύλιση","Επαναφορά συνεδρίας","Γλώσσες"},
        {"he","התחלת קריאה","גררו לכאן מסמך או בחרו קובץ","גלילה חלקה","שחזור ההפעלה הקודמת","שפות"},
        {"hi","पढ़ना शुरू करें","यहाँ दस्तावेज़ खींचें या फ़ाइल चुनें","सहज स्क्रॉलिंग","पिछला सत्र बहाल करें","भाषाएँ"},
        {"hu","Olvasás indítása","Húzzon ide egy dokumentumot, vagy válasszon fájlt","Finom görgetés","Utolsó munkamenet visszaállítása","Nyelvek"},
        {"id","Mulai membaca","Seret dokumen ke sini atau pilih berkas","Gulir halus","Pulihkan sesi terakhir","Bahasa"},
        {"ga","Tosaigh ag léamh","Tarraing cáipéis anseo nó roghnaigh comhad","Scrollú mín","Athchóirigh an seisiún deireanach","Teangacha"},
        {"it","Inizia a leggere","Trascina qui un documento o scegli un file","Scorrimento fluido","Ripristina l’ultima sessione","Lingue"},
        {"ja","読書を始める","ここに文書をドラッグするか、ファイルを選択してください","スムーズスクロール","起動時に前回のセッションを復元","言語"},
        {"jv","Wiwiti maca","Sèrèd dokumèn mréné utawa pilih berkas","Gulung alus","Pulihaké sesi pungkasan","Basa"},
        {"kr","읽기 시작","문서를 여기로 끌어오거나 파일을 선택하세요","부드러운 스크롤","시작할 때 이전 세션 복원","언어"},
        {"ku","دەست بە خوێندنەوە بکە","بەڵگەنامە بۆ ئێرە ڕابکێشە یان پەڕگەیەک هەڵبژێرە","جووڵەی نەرم","دانیشتنی پێشوو بگەڕێنەوە","زمانەکان"},
        {"lv","Sākt lasīt","Ievelciet šeit dokumentu vai izvēlieties failu","Vienmērīga ritināšana","Atjaunot iepriekšējo sesiju","Valodas"},
        {"lt","Pradėti skaityti","Vilkite dokumentą čia arba pasirinkite failą","Sklandus slinkimas","Atkurti paskutinį seansą","Kalbos"},
        {"mk","Започнете со читање","Повлечете документ тука или изберете датотека","Мазно лизгање","Врати ја последната сесија","Јазици"},
        {"ml","വായന തുടങ്ങുക","രേഖ ഇവിടെ വലിച്ചിടുക അല്ലെങ്കിൽ ഫയൽ തിരഞ്ഞെടുക്കുക","സുഗമമായ സ്ക്രോളിങ്","കഴിഞ്ഞ സെഷൻ പുനഃസ്ഥാപിക്കുക","ഭാഷകൾ"},
        {"my","Mula membaca","Seret dokumen ke sini atau pilih fail","Tatal lancar","Pulihkan sesi terakhir","Bahasa"},
        {"ne","पढ्न सुरु गर्नुहोस्","कागजात यहाँ तान्नुहोस् वा फाइल छान्नुहोस्","सहज स्क्रोलिङ","अघिल्लो सत्र पुनर्स्थापना गर्नुहोस्","भाषाहरू"},
        {"no","Begynn å lese","Dra et dokument hit eller velg en fil","Jevn rulling","Gjenopprett forrige økt","Språk"},
        {"nn","Byrja å lesa","Dra eit dokument hit eller vel ei fil","Jamn rulling","Gjenopprett førre økt","Språk"},
        {"fa","شروع مطالعه","سندی را اینجا بکشید یا پرونده‌ای انتخاب کنید","پیمایش روان","بازیابی نشست قبلی","زبان‌ها"},
        {"pl","Zacznij czytać","Przeciągnij dokument tutaj lub wybierz plik","Płynne przewijanie","Przywróć ostatnią sesję","Języki"},
        {"br","Começar a ler","Arraste um documento para cá ou escolha um arquivo","Rolagem suave","Restaurar a última sessão","Idiomas"},
        {"pt","Começar a ler","Arraste um documento para aqui ou escolha um ficheiro","Deslocamento suave","Restaurar a última sessão","Idiomas"},
        {"pa","ਪੜ੍ਹਨਾ ਸ਼ੁਰੂ ਕਰੋ","ਦਸਤਾਵੇਜ਼ ਇੱਥੇ ਖਿੱਚੋ ਜਾਂ ਫ਼ਾਈਲ ਚੁਣੋ","ਸੁਚਾਰੂ ਸਕ੍ਰੋਲਿੰਗ","ਪਿਛਲਾ ਸੈਸ਼ਨ ਮੁੜ ਖੋਲ੍ਹੋ","ਭਾਸ਼ਾਵਾਂ"},
        {"ro","Începe lectura","Trage un document aici sau alege un fișier","Derulare lină","Restabilește ultima sesiune","Limbi"},
        {"ru","Начать чтение","Перетащите сюда документ или выберите файл","Плавная прокрутка","Восстановить прошлый сеанс","Языки"},
        {"sat","ᱯᱟᱲᱦᱟᱣ ᱮᱦᱚᱵ ᱢᱮ","ᱱᱚᱸᱰᱮ ᱫᱚᱞᱤᱞ ᱚᱨ ᱢᱮ ᱥᱮ ᱨᱮᱫ ᱵᱟᱪᱷᱟᱣ ᱢᱮ","ᱞᱮᱵᱮᱡ ᱥᱠᱨᱚᱞ","ᱢᱟᱲᱟᱝ ᱥᱮᱥᱚᱱ ᱨᱩᱣᱟᱹᱲ ᱢᱮ","ᱯᱟᱹᱨᱥᱤ"},
        {"sr-rs","Почните да читате","Превуците документ овде или изаберите датотеку","Глатко померање","Врати претходну сесију","Језици"},
        {"sp-rs","Počnite da čitate","Prevucite dokument ovde ili izaberite datoteku","Glatko pomeranje","Vrati prethodnu sesiju","Jezici"},
        {"sn","Tanga kuverenga","Dhonza gwaro pano kana sarudza faira","Kutsvedza zvinyoro","Dzosa chikamu chapfuura","Mitauro"},
        {"si","කියවීම අරඹන්න","ලේඛනයක් මෙතැනට අදින්න හෝ ගොනුවක් තෝරන්න","සුමට අනුචලනය","පසුගිය සැසිය යළි පිහිටුවන්න","භාෂා"},
        {"sk","Začať čítať","Presuňte sem dokument alebo vyberte súbor","Plynulé posúvanie","Obnoviť poslednú reláciu","Jazyky"},
        {"sl","Začni brati","Sem povlecite dokument ali izberite datoteko","Gladko drsenje","Obnovi prejšnjo sejo","Jeziki"},
        {"es","Empezar a leer","Arrastra un documento aquí o elige un archivo","Desplazamiento suave","Restaurar la última sesión","Idiomas"},
        {"sv","Börja läsa","Dra hit ett dokument eller välj en fil","Mjuk rullning","Återställ senaste sessionen","Språk"},
        {"tl","Magsimulang magbasa","Mag-drag ng dokumento rito o pumili ng file","Maayos na pag-scroll","Ibalik ang huling sesyon","Mga wika"},
        {"ta","படிக்கத் தொடங்குங்கள்","ஆவணத்தை இங்கே இழுக்கவும் அல்லது கோப்பைத் தேர்ந்தெடுக்கவும்","மென்மையான நகர்த்தல்","கடைசி அமர்வை மீட்டமை","மொழிகள்"},
        {"th","เริ่มอ่าน","ลากเอกสารมาที่นี่หรือเลือกไฟล์","เลื่อนอย่างนุ่มนวล","คืนค่าเซสชันล่าสุด","ภาษา"},
        {"tr","Okumaya başla","Belgeyi buraya sürükleyin veya dosya seçin","Akıcı kaydırma","Son oturumu geri yükle","Diller"},
        {"uk","Почати читання","Перетягніть документ сюди або виберіть файл","Плавне прокручування","Відновити останній сеанс","Мови"},
        {"uz","O‘qishni boshlash","Hujjatni shu yerga torting yoki fayl tanlang","Ravon aylantirish","Oxirgi seansni tiklash","Tillar"},
        {"vn","Bắt đầu đọc","Kéo tài liệu vào đây hoặc chọn tệp","Cuộn mượt","Khôi phục phiên trước","Ngôn ngữ"},
        {"cy","Dechrau darllen","Llusgwch ddogfen yma neu dewiswch ffeil","Sgrolio llyfn","Adfer y sesiwn ddiwethaf","Ieithoedd"},
    };
    for(int i=0;i<5;i++)if(str::Eq(key,keys[i])){
        for(auto& row:phrases)if(str::Eq(code,row[0]))return row[i+1];
        return key;
    }
    return nullptr;
}
struct LocalText {std::string narrow;std::wstring wide;};
static const LocalText& translated(const char* key,const char* simplified,const char* english){
    static std::map<std::string,LocalText> cache;
    const char* code=trans::GetCurrentLangCode();
    if(!code)code="en";
    std::string id=std::string(code)+"|"+key+"|"+simplified+"|"+(english?english:"");
    auto& item=cache[id];
    if(!item.narrow.empty())return item;
    const char* label=nullptr;
    if(str::Eq(code,"cn"))label=simplified;
    else if(str::Eq(code,"en"))label=english?english:key;
    else label=readerText(code,key);
    if(!label&&str::Eq(code,"tw")){
        static const char* const traditional[][2]={
            {"设置","設定"},{"阅读设置","閱讀設定"},{"阅读偏好","閱讀偏好"},{"更多阅读设置","更多閱讀設定"},
            {"最近打开","最近開啟"},{"经常阅读","經常閱讀"},{"按频率排序","依頻率排序"},{"按时间排序","依時間排序"},
            {"打开文件","開啟檔案"},{"打开","開啟"},{"快捷键","快速鍵"},{"布局、缩放与阅读记录","版面、縮放與閱讀記錄"},
            {"界面语言","介面語言"},{"搜索语言或代码","搜尋語言或代碼"},{"没有找到匹配的语言","找不到相符的語言"},
            {"平滑滚动","平滑捲動"},{"搜索文档","搜尋文件"},{"页面布局","頁面配置"},{"调整布局和缩放","調整版面與縮放"},
            {"打开的文档会显示在这里","開啟的文件會顯示在這裡"},{"最近打开的文档已隐藏","已隱藏最近開啟的文件"},
            {"文档目录","文件目錄"},{"我的收藏","我的最愛"},{"隐藏列表","隱藏清單"},{"显示列表","顯示清單"},
        };
        for(auto& pair:traditional)if(str::Eq(simplified,pair[0])){label=pair[1];break;}
        if(!label){
            auto in=ToWStrTemp(simplified);
            wchar_t result[512]{};
            if(LCMapStringEx(L"zh-TW",LCMAP_TRADITIONAL_CHINESE,in,-1,result,512,nullptr,nullptr,0))
                label=ToUtf8Temp(result);
        }
    }
    bool catalog=!label;
    if(catalog)label=_TRA(key);
    item.wide=ToWStrTemp(label);
    auto& s=item.wide;
    for(size_t i=0;i<s.size();){
        if(i+3<s.size()&&s[i]=='('&&s[i+1]=='&'&&s[i+3]==')'){s.erase(i,4);continue;}
        if(s[i]=='&'&&i+1<s.size()&&s[i+1]!=' '){s.erase(i,1);continue;}
        i++;
    }
    if(s.size()>3&&s.compare(s.size()-3,3,L"...")==0)s.resize(s.size()-3);
    while(!s.empty()&&(s.back()==L':'||s.back()==L'：'||s.back()==L' '||s.back()==L'…'))s.pop_back();
    if(catalog&&english)if(const char* shortcut=strstr(english,"   "))s+=ToWStrTemp(shortcut);
    item.narrow=ToUtf8Temp(s.c_str());
    return item;
}
const char* local(const char* key,const char* simplified,const char* english){
    return translated(key,simplified,english).narrow.c_str();
}
const wchar_t* ui(const char* key,const char* simplified,const char* english){
    return translated(key,simplified,english).wide.c_str();
}
}
