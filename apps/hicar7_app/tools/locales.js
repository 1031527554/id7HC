'use strict';
/**
 * locales.js — RHMI 文本包（我们只有三个 SID）。
 *
 * **语言集合取自上游真实应用**：mgu-store 的 robertn_store 与 idrive-apps 的应用都发 **32–37 个** locale；
 * 我们最初只发了 6 个 → 车机语言不在其中时，磁贴上就没有可用的词（应用列表里那一行会显示不出来/显示原始 SID）。
 * 所以这里补齐到**与参照应用完全相同的 37 个 locale**。
 *
 * ⚠️ **翻译状态**：`en_GB`/`en_US`/`zh_CN`/`zh_TW` 是原始文案；其余是**待母语者校对的草稿**
 * （三句短 UI 文案：品牌名 HiCar、状态"未连接"、提示"先在 Store 启动接收服务再连手机"）。
 * 品牌名 HiCar 与参照应用对 "Apps" 的处理一致——**不翻译**。
 * 校对方式：改这里 → 跑 `node tools/gen_rhmi.js` → `node tools/test_rhmi.js`。
 */
const TITLE = 'HiCar';

/** 三句话的草稿翻译（键 = locale，值与参照 app 的 locale 集合一一对应） */
const TRANSLATIONS = {
    ar_AE: ['غير متصل', 'ابدأ مستقبل HiCar من المتجر، ثم وصّل هاتفك.'],
    cs_CZ: ['Nepřipojeno', 'Spusťte v obchodu přijímač HiCar a připojte telefon.'],
    da_DK: ['Ikke forbundet', 'Start HiCar-modtageren i Store, og tilslut derefter din telefon.'],
    de_DE: ['Nicht verbunden', 'HiCar-Empfänger im Store starten und dann das Telefon verbinden.'],
    el_GR: ['Μη συνδεδεμένο', 'Ξεκινήστε τον δέκτη HiCar στο Store και μετά συνδέστε το τηλέφωνό σας.'],
    en_GB: ['Not connected', 'Start the HiCar receiver in the Store, then connect your phone.'],
    en_US: ['Not connected', 'Start the HiCar receiver in the Store, then connect your phone.'],
    es_ES: ['Sin conexión', 'Inicia el receptor HiCar en Store y luego conecta tu teléfono.'],
    es_MX: ['Sin conexión', 'Inicia el receptor HiCar en Store y después conecta tu teléfono.'],
    fi_FI: ['Ei yhteyttä', 'Käynnistä HiCar-vastaanotin Storessa ja yhdistä puhelimesi.'],
    fr_CA: ['Non connecté', 'Démarrez le récepteur HiCar dans le Store, puis connectez votre téléphone.'],
    fr_FR: ['Non connecté', 'Démarrez le récepteur HiCar dans le Store, puis connectez votre téléphone.'],
    he_IL: ['לא מחובר', 'הפעל את מקלט HiCar בחנות, ואז חבר את הטלפון.'],
    hu_HU: ['Nincs kapcsolat', 'Indítsa el a HiCar vevőt a Store-ban, majd csatlakoztassa a telefonját.'],
    id_ID: ['Tidak terhubung', 'Jalankan penerima HiCar di Store, lalu sambungkan ponsel Anda.'],
    it_IT: ['Non connesso', 'Avvia il ricevitore HiCar nello Store, poi collega il telefono.'],
    ja_JP: ['未接続', 'Store で HiCar レシーバーを起動してから、スマートフォンを接続してください。'],
    ko_KR: ['연결되지 않음', 'Store에서 HiCar 수신기를 시작한 뒤 휴대폰을 연결하세요.'],
    nl_BE: ['Niet verbonden', 'Start de HiCar-ontvanger in de Store en verbind daarna je telefoon.'],
    nl_NL: ['Niet verbonden', 'Start de HiCar-ontvanger in de Store en verbind daarna je telefoon.'],
    no_NO: ['Ikke tilkoblet', 'Start HiCar-mottakeren i Store, og koble til telefonen.'],
    pl_PL: ['Nie połączono', 'Uruchom odbiornik HiCar w Store, a następnie podłącz telefon.'],
    pt_BR: ['Não conectado', 'Inicie o receptor HiCar na Store e conecte o telefone.'],
    pt_PT: ['Não ligado', 'Inicie o recetor HiCar na Store e ligue o telemóvel.'],
    ro_RO: ['Neconectat', 'Porniți receptorul HiCar din Store, apoi conectați telefonul.'],
    ru_RU: ['Не подключено', 'Запустите приёмник HiCar в Store и подключите телефон.'],
    sk_SK: ['Nepripojené', 'Spustite prijímač HiCar v Store a pripojte telefón.'],
    sl_SI: ['Ni povezave', 'Zaženite sprejemnik HiCar v trgovini Store in povežite telefon.'],
    sv_SE: ['Inte ansluten', 'Starta HiCar-mottagaren i Store och anslut sedan telefonen.'],
    th_TH: ['ไม่ได้เชื่อมต่อ', 'เริ่มตัวรับ HiCar ใน Store แล้วเชื่อมต่อโทรศัพท์ของคุณ'],
    tr_TR: ['Bağlı değil', "Store'da HiCar alıcısını başlatın, ardından telefonunuzu bağlayın."],
    uk_UA: ['Не підключено', 'Запустіть приймач HiCar у Store і підключіть телефон.'],
    vi_VN: ['Chưa kết nối', 'Khởi động bộ nhận HiCar trong Store, sau đó kết nối điện thoại.'],
    zh_CN: ['未连接', '请先在 Store 中启动 HiCar 接收服务，再用手机连接。'],
    zh_TW: ['未連接', '請先在 Store 中啟動 HiCar 接收服務，再用手機連線。'],
    zh_yue_Hans_CN: ['未连接', '请先在 Store 入面启动 HiCar 接收服务，再用手机连接。'],
    zh_yue_Hant_CN: ['未連接', '請先在 Store 入面啟動 HiCar 接收服務，再用手機連線。']
};

/** 参照应用使用的 locale 集合（用来断言"我们至少覆盖它"） */
const REFERENCE_LOCALES = [
    'ar_AE', 'cs_CZ', 'da_DK', 'de_DE', 'el_GR', 'en_GB', 'en_US', 'es_ES', 'es_MX', 'fi_FI',
    'fr_CA', 'fr_FR', 'he_IL', 'hu_HU', 'id_ID', 'it_IT', 'ja_JP', 'ko_KR', 'nl_BE', 'nl_NL',
    'no_NO', 'pl_PL', 'pt_BR', 'pt_PT', 'ro_RO', 'ru_RU', 'sk_SK', 'sl_SI', 'sv_SE', 'th_TH',
    'tr_TR', 'uk_UA', 'vi_VN', 'zh_CN', 'zh_TW', 'zh_yue_Hans_CN', 'zh_yue_Hant_CN'
];

/** 展开成 RHMI 文本包：{ SID_HICAR7_TITLE, SID_HICAR7_STATUS, SID_HICAR7_HINT } */
const LOCALES = {};
Object.keys(TRANSLATIONS).forEach((locale) => {
    const pair = TRANSLATIONS[locale];
    LOCALES[locale] = {
        SID_HICAR7_TITLE: TITLE,
        SID_HICAR7_STATUS: pair[0],
        SID_HICAR7_HINT: pair[1]
    };
});

/* 自带一条自检：集合必须覆盖参照应用，且每句都非空（生成器与测试都会用到） */
REFERENCE_LOCALES.forEach((locale) => {
    if (!LOCALES[locale]) throw new Error('缺少参照应用使用的 locale: ' + locale);
});
Object.keys(LOCALES).forEach((locale) => {
    Object.keys(LOCALES[locale]).forEach((sid) => {
        if (!String(LOCALES[locale][sid]).length) throw new Error(locale + ' 的 ' + sid + ' 为空');
    });
});

module.exports = { LOCALES: LOCALES, REFERENCE_LOCALES: REFERENCE_LOCALES, SIDS: Object.keys(LOCALES.en_GB) };
