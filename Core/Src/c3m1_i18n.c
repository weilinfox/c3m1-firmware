/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_i18n.c
 * @brief       4-language menu string table (EN / zh-CN / zh-HK / ja).
 *              Each entry documents its official camera manual source (Leica M11/Q3/SL3,
 *              Sony Alpha CN/HK/JP Help Guides, Pentax K-3/K-1, or C3M1 hardware term).
 */

#include "c3m1_i18n.h"
#include "c3m1_cfg.h"

/* Native self-names for LANGUAGE selector (always readable regardless of active language) */
static const char *const s_lang_native[C3M1_LANG_COUNT] = {
    "ENGLISH",
    "简体中文",
    "繁體中文",
    "日本語",
};

/* Order: { EN, zh-CN (简体中文), zh-HK (香港繁體), ja (日本語) } */
static const char *const s_strings[STR_COUNT][C3M1_LANG_COUNT] = {
    /* ---- Page titles ---- */
    [STR_TITLE_MAIN]          = { "C3M1 MENU",          "C3M1 菜单",      "C3M1 選單",       "C3M1 メニュー" },            /* Leica M11 */
    [STR_TITLE_HDR]           = { "HDR SETTINGS",       "HDR 设置",       "HDR 設定",        "HDR 設定" },                  /* Leica M11 style */
    [STR_TITLE_COLOR]         = { "COLOR MODE",         "色彩模式",       "色彩模式",        "カラーモード" },               /* Leica/Fuji/Sony */
    [STR_TITLE_ISO]           = { "ISO SETTINGS",       "ISO 设置",       "ISO 設定",        "ISO 設定" },                  /* Leica M11 */
    [STR_TITLE_LENS]          = { "LENS PROFILES",      "镜头配置",       "鏡頭設定檔",      "レンズプロファイル" },         /* Leica M11/SL3 */
    [STR_TITLE_ASSIST]        = { "CAPTURE ASSISTANTS", "拍摄辅助",       "拍攝輔助",        "撮影アシスト" },               /* Leica M11 */
    [STR_TITLE_CONTROL]       = { "CUSTOMIZE CONTROL",  "自定义控制",     "自訂控制",        "カスタムコントロール" },       /* Leica M11 */
    [STR_TITLE_CAMERA]        = { "CAMERA SETTINGS",    "相机设置",       "相機設定",        "カメラ設定" },                 /* Leica M11 */

    /* ---- Menu item labels ---- */
    [STR_ITEM_EXP_MODE]       = { "EXPOSURE MODE",      "曝光模式",       "曝光模式",        "露出モード" },                 /* Leica Q3/SL3, Sony */
    [STR_ITEM_COLOR_MODE]     = { "COLOR STYLE",        "色彩风格",       "色彩風格",        "カラースタイル" },             /* Leica/Sony Creative Look */
    [STR_ITEM_SD_LUT]         = { "SD LUT",             "SD 外置滤镜",    "SD 外置濾鏡",     "SD 外部LUT" },                 /* Panasonic REAL TIME LUT / C3M1 */
    [STR_ITEM_LUT_STRENGTH]   = { "LUT STRENGTH",       "滤镜强度",       "濾鏡強度",        "LUT 強度" },                   /* Panasonic/Sony LUT Opacity */
    [STR_ITEM_DRIVE_MODE]     = { "DRIVE MODE",         "驱动模式",       "驅動模式",        "ドライブモード" },             /* Leica M11, Sony CN/HK/JP */
    [STR_ITEM_SAVE_MODE]      = { "FILE FORMAT",        "文件格式",       "檔案格式",        "ファイル形式" },               /* Leica M11, Sony CN/HK/JP */
    [STR_ITEM_SHUTTER_DIAL]   = { "SHUTTER DIAL",       "快门波轮",       "快門撥盤",        "シャッターダイヤル" },         /* Leica/Fuji/C3M1 */
    [STR_ITEM_HDR_MODE]       = { "HDR MODE",           "HDR 模式",       "HDR 模式",        "HDR モード" },                 /* Pentax/Sony */
    [STR_ITEM_JSR_MODE]       = { "JSR BURST",          "JSR 连拍",       "JSR 連拍",        "JSR 連写" },                   /* C3M1 JSR */
    [STR_ITEM_WB_MODE]        = { "WHITE BALANCE",      "白平衡",         "白平衡",          "ホワイトバランス" },           /* Leica M11, Sony */
    [STR_ITEM_EV_COMP]        = { "EXPOSURE COMP",      "曝光补偿",       "曝光補償",        "露出補正" },                   /* Leica M11, Sony */
    [STR_ITEM_METER_MODE]     = { "METERING MODE",      "测光模式",       "測光模式",        "測光モード" },                 /* Leica M11, Sony */
    [STR_ITEM_MAX_ISO]        = { "MAX AUTO ISO",       "最大自动 ISO",   "最大自動 ISO",    "自動ISO上限" },                /* Leica M11 */
    [STR_ITEM_MIN_SHT]        = { "MIN AUTO SHUTTER",   "最低自动快门",   "最低自動快門",    "低速限界" },                   /* Leica M11 / Sony JP */
    [STR_ITEM_LENS_PROFILE]   = { "LENS PROFILE",       "镜头预设",       "鏡頭預設",        "レンズ選択" },                 /* Leica M11/SL3 */
    [STR_ITEM_LENS_FOCAL]     = { "FOCAL LENGTH",       "镜头焦距",       "鏡頭焦距",        "焦点距離" },                   /* Leica/Sony */
    [STR_ITEM_LENS_APERTURE]  = { "LENS APERTURE",      "镜头光圈",       "鏡頭光圈",        "絞り値" },                     /* Leica/Sony */
    [STR_ITEM_LENS_DIST]      = { "DISTORTION COMP",    "失真补偿",       "失真補償",        "歪曲収差補正" },               /* Sony CN/HK/JP */
    [STR_ITEM_LENS_VIG]       = { "VIGNETTE COMP",      "暗角补偿",       "暗角補償",        "周辺光量補正" },               /* Sony/Pentax/Leica */
    [STR_ITEM_LENS_CENTER]    = { "OPTICAL CENTER",     "光心校准",       "光心校準",        "光軸中心補正" },               /* C3M1 */
    [STR_ITEM_INCAM_DIST]     = { "IN-CAM DISTORT",     "机内畸变校正",   "機內畸變校正",    "カメラ内歪曲補正" },           /* C3M1 */
    [STR_ITEM_HIGH_ISO_NR]    = { "HIGH ISO NR",        "高 ISO 降噪",    "高 ISO 雜訊消除", "高感度NR" },                   /* Sony CN/HK/JP */
    [STR_ITEM_ANTI_ALIAS]     = { "ANTI-ALIASING",      "抗锯齿",         "抗鋸齒",          "アンチエイリアス" },           /* Pentax/C3M1 */
    [STR_ITEM_FLICKER]        = { "ANTI-FLICKER",       "防闪烁",         "防閃爍",          "フリッカー低減" },             /* Pentax K-3, Sony HK */
    [STR_ITEM_DARK_CAL]       = { "DARK CALIBRATION",   "黑场校准",       "黑場校準",        "ダーク補正" },                 /* C3M1 */
    [STR_ITEM_FOCUS_AID]      = { "FOCUS ASSIST",       "对焦辅助",       "對焦輔助",        "フォーカス補助" },
    [STR_ITEM_PEAK_COLOR]     = { "PEAKING COLOR",      "峰值颜色",       "峰值顏色",        "ピーキング色" },               /* Sony CN/HK/JP */
    [STR_ITEM_HISTOGRAM]      = { "HISTOGRAM",          "直方图",         "直方圖",          "ヒストグラム" },               /* Leica M11, Sony */
    [STR_ITEM_GRID]           = { "GRID LINE",          "网格线",         "網格線",          "グリッドライン" },             /* Leica M11, Sony CN/HK/JP */
    [STR_ITEM_LUT_PREVIEW]    = { "LUT PREVIEW",        "LUT 预览",       "LUT 預覽",        "LUT プレビュー" },             /* Panasonic/Sony LUT Assist */
    [STR_ITEM_LANGUAGE]       = { "LANGUAGE",           "语言",           "語言",            "言語" },                       /* Leica M11, Sony */
    [STR_ITEM_BAT_DISP]       = { "BATTERY DISPLAY",    "电量显示",       "電量顯示",        "バッテリー表示" },             /* Sony/C3M1 */
    [STR_ITEM_FILM_LEVER]     = { "FILM LEVER",         "过片扳手",       "過片桿",          "巻上げレバー" },               /* Leica M / C3M1 */
    [STR_ITEM_AUTO_SLEEP]     = { "AUTO SLEEP",         "自动休眠",       "自動休眠",        "オートスリープ" },             /* Leica/Sony HK/C3M1 */
    [STR_ITEM_BOOT_CLOCK]     = { "BOOT DATE/TIME",     "开机日期/时间",  "開機日期/時間",   "起動時日時設定" },             /* Leica M11 / C3M1 */
    [STR_ITEM_PB_SKIP_BRK]    = { "HIDE HDR SOURCE",    "隐藏 HDR 原片",  "隱藏 HDR 原片",   "HDR元画像非表示" },            /* C3M1 */
    [STR_ITEM_DEL_HDR_BRK]    = { "DELETE HDR SOURCE",  "删除 HDR 原片",  "刪除 HDR 原片",   "HDR元画像削除" },              /* C3M1 */
    [STR_ITEM_FORMAT_SD]      = { "FORMAT SD",          "格式化 SD 卡",   "格式化 SD 卡",    "SDカード初期化" },             /* Leica M11 */
    [STR_ITEM_CNT_FORMAT]     = { "COUNTER FORMAT",     "计数格式",       "計數格式",        "カウンター形式" },             /* C3M1 */
    [STR_ITEM_DEBUG_INFO]     = { "DEBUG INFO",         "调试信息",       "除錯資訊",        "デバッグ情報" },               /* C3M1 */
    [STR_ITEM_SD_INFO]        = { "CAMERA INFO",        "相机信息",       "相機資訊",        "カメラ情報" },                 /* Leica M11 */
    [STR_ITEM_FW_UPDATE]      = { "FIRMWARE UPDATE",    "固件更新",       "韌體更新",        "ファームウェア更新" },         /* Leica M11 CN/HK/JP, Sony HK */
    [STR_ITEM_SWD_LINK]       = { "PC LINK",            "电脑联机",       "電腦連線",        "PC接続" },                     /* C3M1 */
    [STR_ITEM_SUB_HDR]        = { "HDR SETTINGS",       "HDR 设置",       "HDR 設定",        "HDR 設定" },                  /* Leica M11 style */
    [STR_ITEM_SUB_COLOR]      = { "COLOR MODE",         "色彩模式",       "色彩模式",        "カラーモード" },               /* Leica/Fuji/Sony */
    [STR_ITEM_SUB_ISO]        = { "ISO SETTINGS",       "ISO 设置",       "ISO 設定",        "ISO 設定" },                  /* Leica M11 */
    [STR_ITEM_SUB_LENS]       = { "LENS PROFILES",      "镜头配置",       "鏡頭設定檔",      "レンズプロファイル" },         /* Leica M11/SL3 */
    [STR_ITEM_SUB_ASSIST]     = { "CAPTURE ASSISTANTS", "拍摄辅助",       "拍攝輔助",        "撮影アシスト" },               /* Leica M11 */
    [STR_ITEM_SUB_CONTROL]    = { "CUSTOMIZE CONTROL",  "自定义控制",     "自訂控制",        "カスタムコントロール" },       /* Leica M11 */
    [STR_ITEM_SUB_CAMERA]     = { "CAMERA SETTINGS",    "相机设置",       "相機設定",        "カメラ設定" },                 /* Leica M11 */
    [STR_ITEM_EXIT]           = { "EXIT MENU",          "退出菜单",       "退出選單",        "メニュー終了" },               /* C3M1 */

    /* ---- Option values ---- */
    [STR_VAL_OFF]             = { "OFF",                "关",             "關",              "オフ" },                       /* Leica/Sony */
    [STR_VAL_ON]              = { "ON",                 "开",             "開",              "オン" },                       /* Leica/Sony */
    [STR_VAL_AUTO]            = { "AUTO",               "自动",           "自動",            "オート" },                     /* Leica/Sony */
    [STR_VAL_CUSTOM]          = { "CUSTOM",             "自定义",         "自訂",            "カスタム" },                   /* Leica/Sony */
    [STR_VAL_NONE]            = { "NONE",               "无",             "無",              "なし" },                       /* Leica/Sony */
    [STR_VAL_BACK]            = { "BACK",               "返回",           "返回",            "戻る" },                       /* Leica/Sony */
    [STR_VAL_NO]              = { "NO",                 "否",             "否",              "いいえ" },                     /* Leica/Sony */
    [STR_VAL_YES]             = { "YES",                "是",             "是",              "はい" },                       /* Leica/Sony */
    [STR_VAL_COLOR]           = { "COLOR",              "彩色",           "彩色",            "カラー" },                     /* Leica/Sony */
    [STR_VAL_CANDY]           = { "CANDY",              "糖果色",         "糖果色",          "キャンディ" },                 /* LUMIX Real-Time LUT */
    [STR_VAL_CANDY2]          = { "CANDY 2",            "糖果色 2",       "糖果色 2",        "キャンディ 2" },               /* Classic original Candy */
    [STR_VAL_CLEAR]           = { "CLEAR",              "清透",           "清透",            "クリア" },                     /* Clear-S translucent LUT */
    [STR_VAL_BW]              = { "B&W",                "黑白",           "黑白",            "モノクロ" },                   /* Leica M11 */
    [STR_VAL_BW_HC]           = { "B&W HC",             "高反差黑白",     "高反差黑白",      "モノクロHC" },                 /* Leica M11 Monochrome HC */
    [STR_VAL_BW_RED]          = { "B&W RED",            "红滤镜黑白",     "紅濾鏡黑白",      "モノクロ赤" },                 /* Fuji Acros+R / Leica */
    [STR_VAL_SINGLE]          = { "SINGLE",             "单拍",           "單拍",            "単写" },                       /* Leica/Sony */
    [STR_VAL_BURST]           = { "BURST",              "连拍",           "連拍",            "連写" },                       /* Leica/Sony */
    [STR_VAL_AEB_3F]          = { "AEB 3F",             "包围 3张",       "包圍 3張",        "AEB 3枚" },                    /* Leica/Sony */
    [STR_VAL_DIAL_MARKED]     = { "MARKED",             "刻度",           "刻度",            "目盛" },                       /* C3M1 */
    [STR_VAL_DIAL_RELATIVE]   = { "RELATIVE",           "相对",           "相對",            "相対" },                       /* C3M1 */
    [STR_VAL_METER_STD]       = { "STD",                "多区",           "多區",            "マルチ" },                     /* Leica M11 Multi-field */
    [STR_VAL_METER_CENTER]    = { "CENTER",             "中央重点",       "中央重點",        "中央重点" },                   /* Leica M11 Center-weighted */
    [STR_VAL_METER_HIGHLIGHT] = { "HIGHLIGHT",          "高光重点",       "高光重點",        "ハイライト" },                 /* Leica M11 Highlight-weighted */
    [STR_VAL_FOCUS_PEAKING]   = { "PEAKING",            "峰值",           "峰值",            "ピーキング" },
    [STR_VAL_FOCUS_PRISM_S]   = { "PRISM S",            "微棱镜(小)",     "微稜鏡(小)",      "プリズム小" },
    [STR_VAL_FOCUS_PRISM_L]   = { "PRISM L",            "微棱镜(大)",     "微稜鏡(大)",      "プリズム大" },
    [STR_VAL_PEAK_RED]        = { "RED",                "红",             "紅",              "レッド" },                     /* Sony CN/HK/JP */
    [STR_VAL_PEAK_YELLOW]     = { "YELLOW",             "黄",             "黃",              "イエロー" },                   /* Sony CN/HK/JP */
    [STR_VAL_PEAK_WHITE]      = { "WHITE",              "白",             "白",              "ホワイト" },                   /* Sony CN/HK/JP */
    [STR_VAL_PEAK_BLUE]       = { "BLUE",               "蓝",             "藍",              "ブルー" },                     /* Sony CN/HK/JP */
    [STR_VAL_BAT_VOLTAGE]     = { "VOLTAGE",            "电压",           "電壓",            "電圧" },                       /* C3M1 */
    [STR_VAL_BAT_PERCENT]     = { "PERCENT",            "百分比",         "百分比",          "残量%" },                      /* Sony/C3M1 */
    [STR_VAL_MIN_5]           = { "5 MIN",              "5分钟",          "5分鐘",           "5分" },                        /* Leica/Sony */
    [STR_VAL_MIN_10]          = { "10 MIN",             "10分钟",         "10分鐘",          "10分" },                       /* Leica/Sony */
    [STR_VAL_MIN_15]          = { "15 MIN",             "15分钟",         "15分鐘",          "15分" },                       /* Leica/Sony */
    [STR_VAL_MIN_20]          = { "20 MIN",             "20分钟",         "20分鐘",          "20分" },                       /* Leica/Sony */
    [STR_VAL_MIN_25]          = { "25 MIN",             "25分钟",         "25分鐘",          "25分" },                       /* Leica/Sony */
    [STR_VAL_CNT_STOCK]       = { "STOCK",              "原厂",           "原廠",            "標準" },                       /* C3M1 */
    [STR_VAL_CNT_WL]          = { "WEAR-LVL",           "磨损均衡",       "磨損均衡",        "均等化" },                     /* C3M1 */

    /* ---- Header & popup hints (12px) ---- */
    [STR_HINT_NAV]            = { "DIAL:NAV SHOT:OK ASA:BACK",           "波轮:选 快门:定 ASA:返",         "撥盤:選 快門:定 ASA:返",         "回:選 押:決定 ASA:戻" },
    [STR_HINT_INFO_BACK]      = { "PRESS SHOT/ASA:BACK",                 "按快门或ASA返回",                "按快門或ASA返回",                "押/ASA:戻る" },
    [STR_HINT_ADJ_0]          = { "DIAL:ADJ 4X:0 SHOT:OK ASA:BACK",      "波轮:调 4X:0 快门:定 ASA:返",    "撥盤:調 4X:0 快門:定 ASA:返",    "回:調 4X:0 押:決定 ASA:戻" },
    [STR_HINT_ADJ_6MM]        = { "DIAL:ADJ 4X:6mm SHOT:OK ASA:BACK",    "波轮:调 4X:6mm 快门:定 ASA:返",  "撥盤:調 4X:6mm 快門:定 ASA:返",  "回:調 4X:6mm 押:決定 ASA:戻" },
    [STR_HINT_ADJ_F0]         = { "DIAL:ADJ 4X:F0 SHOT:OK ASA:BACK",     "波轮:调 4X:F0 快门:定 ASA:返",   "撥盤:調 4X:F0 快門:定 ASA:返",   "回:調 4X:F0 押:決定 ASA:戻" },
    [STR_HINT_CTR_X]          = { "DIAL:ADJ 4X:0 SHOT:NEXT ASA:BACK",    "波轮:调 4X:0 快门:下项 ASA:返",  "撥盤:調 4X:0 快門:下項 ASA:返",  "回:調 4X:0 押:次へ ASA:戻" },
    [STR_HINT_CTR_Y]          = { "DIAL:ADJ 4X:0 SHOT:SAVE ASA:BACK",    "波轮:调 4X:0 快门:保存 ASA:返",  "撥盤:調 4X:0 快門:儲存 ASA:返",  "回:調 4X:0 押:保存 ASA:戻" },
    [STR_HINT_CLK_NEXT_FIRST] = { "DIAL:ADJ   SHOT:NEXT",                "波轮:调  快门:下项",             "撥盤:調  快門:下項",             "回:調整  押:次へ" },
    [STR_HINT_CLK_NEXT]       = { "DIAL:ADJ   4X:BACK   SHOT:NEXT",      "波轮:调  4X:上项  快门:下项",    "撥盤:調  4X:上項  快門:下項",    "回:調整  4X:戻る  押:次へ" },
    [STR_HINT_CLK_DONE]       = { "DIAL:ADJ   4X:BACK   SHOT:DONE",      "波轮:调  4X:上项  快门:完成",    "撥盤:調  4X:上項  快門:完成",    "回:調整  4X:戻る  押:完了" },
    [STR_HINT_CLK_HDR_NEXT]   = { "DIAL:ADJ SHOT:NEXT",                  "波轮:调 快门:下项",              "撥盤:調 快門:下項",              "回:調整 押:次へ" },
    [STR_HINT_CLK_HDR_DONE]   = { "DIAL:ADJ SHOT:DONE",                  "波轮:调 快门:完成",              "撥盤:調 快門:完成",              "回:調整 押:完了" },

    /* ---- Footer statuses (12px) ---- */
    [STR_FT_READY]            = { "READY",              "就绪",           "就緒",            "準備完了" },
    [STR_FT_SAVED]            = { "SAVED",              "已保存",         "已儲存",          "保存済" },
    [STR_FT_SESSION]          = { "SESSION",            "本次有效",       "本次有效",        "今回のみ" },
    [STR_FT_UNSAVED]          = { "UNSAVED",            "未保存",         "未儲存",          "未保存" },
    [STR_FT_NO_SD]            = { "NO SD",              "无卡",           "無卡",            "カード無" },
    [STR_FT_CARD_ERR]         = { "CARD ERR",           "卡异常",         "卡異常",          "カード異常" },
    [STR_FT_LOW_BAT]          = { "LOW BAT",            "低电量",         "低電量",          "電池低下" },
    [STR_FT_INFO]             = { "INFO",               "信息",           "資訊",            "情報" },
    [STR_FT_BUSY]             = { "BUSY",               "处理中",         "處理中",          "処理中" },
    [STR_FT_DONE]             = { "DONE",               "完成",           "完成",            "完了" },
    [STR_FT_FAIL]             = { "FAIL",               "失败",           "失敗",            "失敗" },
    [STR_FT_SAVE_ERR]         = { "SAVE ERR",           "保存失败",       "儲存失敗",        "保存失敗" },
    [STR_FT_FLASH_ERR]        = { "FLASH ERR",          "写入失败",       "寫入失敗",        "書込失敗" },

    /* ---- Format SD & modal dialogs ---- */
    [STR_DLG_NO_SD_TITLE]     = { "NO SD CARD!",        "未插入 SD 卡",   "未插入 SD 卡",    "SDカードがありません" },
    [STR_DLG_NO_SD_SUB]       = { "INSERT CARD TO FORMAT", "请先插卡再格式化", "請先插卡再格式化", "カードを挿入してください" },
    [STR_DLG_LOW_BAT_TITLE]   = { "LOW BATTERY!",       "电量不足",       "電量不足",        "バッテリー残量低下" },
    [STR_DLG_LOW_BAT_SUB]     = { "CHARGE > 3.25V TO FORMAT", "需 >3.25V 才可格式化", "需 >3.25V 才可格式化", "3.25V以上で実行可能" },
    [STR_DLG_FMT_CONFIRM_TITLE]={ "FORMAT SD CARD?",    "确认格式化 SD 卡?", "確認格式化 SD 卡?", "SDカードを初期化?" },
    [STR_DLG_FMT_CONFIRM_SUB] = { "ALL PHOTOS WILL BE ERASED", "卡内所有照片将被清除", "卡內所有相片將被清除", "全データが消去されます" },
    [STR_DLG_FMT_BUSY_TITLE]  = { "FORMATTING SD...",   "正在格式化...",  "正在格式化...",   "初期化中..." },
    [STR_DLG_FMT_BUSY_SUB]    = { "DO NOT REMOVE CARD", "请勿拔出存储卡", "請勿拔出記憶卡",  "カードを抜かないでください" },
    [STR_DLG_FMT_INIT_ERR_TITLE]={ "CARD INIT FAILED!", "存储卡初始化失败", "記憶卡初始化失敗", "カード初期化失敗" },
    [STR_DLG_FMT_INIT_ERR_SUB]= { "CHECK / RESEAT CARD", "请检查或重插存储卡", "請檢查或重插記憶卡", "カードを確認してください" },
    [STR_DLG_FMT_OK_TITLE]    = { "FORMAT COMPLETE!",   "格式化完成",     "格式化完成",      "初期化完了" },
    [STR_DLG_FMT_OK_SUB]      = { "CARD READY",         "存储卡已就绪",   "記憶卡已就緒",    "使用可能です" },
    [STR_DLG_FMT_SAVE_ERR_SUB]= { "SETTINGS SAVE ERR",  "配置保存失败",   "設定儲存失敗",    "設定の保存に失敗" },
    [STR_DLG_FMT_FAIL_TITLE]  = { "FORMAT FAILED!",     "格式化失败",     "格式化失敗",      "初期化失敗" },

    /* ---- Camera Info screen ---- */
    [STR_INFO_FS]             = { "FILESYSTEM :",       "文件系统 :",     "檔案系統 :",      "ファイル系:" },
    [STR_INFO_SD_BUS]         = { "SD BUS     :",       "SD 总线  :",     "SD 匯流排:",      "SD バス   :" },
    [STR_INFO_SD_TOTAL]       = { "SD TOTAL   :",       "总容量   :",     "總容量   :",      "総容量    :" },
    [STR_INFO_SD_FREE]        = { "SD FREE    :",       "剩余空间 :",     "剩餘空間 :",      "空き容量  :" },
    [STR_INFO_SHUTTER]        = { "SHUTTER    :",       "快门计数 :",     "快門計數 :",      "シャッター:" },
    [STR_INFO_BATTERY]        = { "BATTERY    :",       "电池电量 :",     "電池電量 :",      "バッテリー:" },
    [STR_INFO_UNFORMATTED]    = { "UNFORMATTED",        "未格式化",       "未格式化",        "未初期化" },
    [STR_INFO_NO_SD]          = { "NO SD CARD",         "无存储卡",       "無記憶卡",        "カードなし" },

    /* ---- Clock UI ---- */
    [STR_CLK_SET_DATE]        = { "SET DATE (1/2)",     "设置日期 (1/2)", "設定日期 (1/2)",  "日付設定 (1/2)" },
    [STR_CLK_SET_TIME]        = { "SET TIME (2/2)",     "设置时间 (2/2)", "設定時間 (2/2)",  "時刻設定 (2/2)" },
    [STR_CLK_YEAR]            = { "YEAR",               "年",             "年",              "年" },
    [STR_CLK_MON]             = { "MON",                "月",             "月",              "月" },
    [STR_CLK_DAY]             = { "DAY",                "日",             "日",              "日" },
    [STR_CLK_HOUR]            = { "HOUR",               "时",             "時",              "時" },
    [STR_CLK_MIN]             = { "MIN",                "分",             "分",              "分" },
    [STR_CLK_SEC]             = { "SEC",                "秒",             "秒",              "秒" },
    [STR_CLK_DATE_LBL]        = { "DATE",               "日期",           "日期",            "日付" },
    [STR_CLK_TIME_LBL]        = { "TIME",               "时间",           "時間",            "時刻" },

    /* ---- Optical center popup axis labels ---- */
    [STR_CTR_AXIS_X]          = { "CENTER X",           "光心 X",         "光心 X",          "中心 X" },
    [STR_CTR_AXIS_Y]          = { "CENTER Y",           "光心 Y",         "光心 Y",          "中心 Y" },
};

const char *c3m1_tr(uint8_t lang, c3m1_str_id_t id)
{
    if (id >= STR_COUNT)
    {
        return "";
    }
    uint8_t l = (lang < C3M1_LANG_COUNT) ? lang : C3M1_LANG_EN;
    return s_strings[id][l];
}

const char *c3m1_lang_native_name(uint8_t lang)
{
    uint8_t l = (lang < C3M1_LANG_COUNT) ? lang : C3M1_LANG_EN;
    return s_lang_native[l];
}
