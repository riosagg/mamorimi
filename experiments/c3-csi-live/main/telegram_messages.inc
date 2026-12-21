/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
// Message id, Japanese, English, Simplified Chinese, Spanish.
// Formatted strings must keep the same printf arguments in every language.
TG_MESSAGE(LOG_BUTTON, "📥 デバッグログを取得", "📥 Get debug log", "📥 获取调试日志", "📥 Descargar registro de depuración")
TG_MESSAGE(LOG_HINT, "最大12時間分のCSVを受け取れます。", "Get up to 12 hours of data as a CSV file.",
    "可获取最近最多12小时的 CSV 记录。", "Recibe hasta 12 horas de datos en un archivo CSV.")
TG_MESSAGE(LOG_USAGE, "直近12時間は /log、時間を選ぶときは /log 1 〜 /log 12 を送ってください。",
    "Send /log for up to 12 hours, or choose /log 1 through /log 12.",
    "发送 /log 获取最近12小时，或发送 /log 1 至 /log 12 指定小时数。",
    "Envía /log para las últimas 12 horas o elige entre /log 1 y /log 12.")
TG_MESSAGE(LOG_DISABLED, "送信できるログがありません。「デバッグログ」で記録とTelegram送信の許可を確認してください。",
    "No log is available. Check recording and Telegram permission under Debug log on the dashboard.",
    "暂无可发送的日志。请在控制面板的调试日志中检查记录状态和 Telegram 发送权限。",
    "No hay registros disponibles. Revisa la grabación y el permiso de envío por Telegram en el panel.")
TG_MESSAGE(LOG_CAPTION, "mamorimi デバッグログ\n%s〜%s（日本時間）\n記録内の反応　横切り %u回・動き %u回・呼吸の候補 %u回",
    "mamorimi debug log\n%s – %s JST\nRecorded responses · Crossings %u · Motion %u · Possible breathing %u",
    "mamorimi 调试日志\n%s 至 %s（日本时间）\n记录的响应　横穿 %u 次 · 动作 %u 次 · 疑似呼吸 %u 次",
    "Registro de depuración de mamorimi\n%s – %s JST\nRespuestas registradas · Cruces %u · Movimiento %u · Posible respiración %u")
TG_MESSAGE(LOG_FAILED, "CSV送信を確認できません。記録状態を確認し、必要なら再度お試しください。",
    "CSV delivery unconfirmed. Check the recording and try again if needed.",
    "无法确认 CSV 是否已发送。请检查记录状态，必要时重试。",
    "No se pudo confirmar el envío del CSV. Comprueba la grabación y vuelve a intentarlo si es necesario.")
TG_MESSAGE(BRIEF_ACTIVE, "6時間以内にセンサーの反応がありました。", "The sensor detected activity in the past 6 hours.",
    "过去6小时内，传感器检测到了活动。", "El sensor detectó actividad en las últimas 6 horas.")
TG_MESSAGE(BRIEF_QUIET, "過去6時間、センサーの反応は確認できませんでした。", "The sensor detected no activity in the past 6 hours.",
    "过去6小时内，传感器未检测到活动。", "El sensor no detectó actividad en las últimas 6 horas.")
TG_MESSAGE(BRIEF_INCOMPLETE, "過去6時間は計測が足りず、様子を確認できません。", "There is too little data to tell whether there was activity in the past 6 hours.",
    "过去6小时内的数据不足，无法判断是否有活动。", "Faltan datos para saber si hubo actividad en las últimas 6 horas.")
TG_MESSAGE(MONITORING, "🟢 計測中", "🟢 Monitoring", "🟢 监测中", "🟢 Monitorizando")
TG_MESSAGE(PREPARING, "計測準備中", "Preparing to monitor", "正在准备监测", "Preparando la monitorización")
TG_MESSAGE(WAITING, "確認待ち", "Waiting for data", "等待数据", "Esperando datos")
TG_MESSAGE(DETECTED, "🟢 反応あり", "🟢 Detected", "🟢 有反应", "🟢 Detectado")
TG_MESSAGE(NOT_DETECTED, "⚪ 反応なし", "⚪ No detection", "⚪ 无反应", "⚪ Sin detección")
TG_MESSAGE(MOVEMENT_AFFECTED, "動きの影響あり", "Affected by movement", "受到活动干扰", "Afectada por el movimiento")
TG_MESSAGE(SCORE, "%s（強さ%d／基準%u）", "%s (score %d / threshold %u)", "%s（强度 %d／阈值 %u）", "%s (intensidad %d / umbral %u)")
TG_MESSAGE(MEASUREMENT,
    "mamorimi\n📡 いまの様子\n%s\n横切り：%s\n動き：%s\n呼吸の候補：%s",
    "mamorimi\n📡 Current readings\n%s\nCrossing: %s\nMotion: %s\nPossible breathing: %s",
    "mamorimi\n📡 当前读数\n%s\n穿越：%s\n活动：%s\n疑似呼吸：%s",
    "mamorimi\n📡 Lecturas actuales\n%s\nCruce: %s\nMovimiento: %s\nPosible respiración: %s")
TG_MESSAGE(HISTORY, "📊 検知の記録（直近6時間）", "📊 Detections in the past 6 hours",
    "📊 过去6小时的检测记录", "📊 Detecciones en las últimas 6 horas")
TG_MESSAGE(HISTORY_LINE, "\n%s：%s", "\n%s: %s", "\n%s：%s", "\n%s: %s")
TG_MESSAGE(HISTORY_PARTIAL, "回数は計測できた範囲のものです。", "Counts cover only the periods observed.",
    "次数仅含有观测数据的时段。", "Los recuentos solo incluyen los periodos observados.")
TG_MESSAGE(RECENT_WITHIN_HOUR, "%u回（最後は1時間以内）", "%u (last within the past hour)",
    "%u 次（最近一次在1小时内）", "%u (última en la última hora)")
TG_MESSAGE(RECENT_HOURS_AGO, "%u回（最後は約%u時間前）", "%u (last about %u h ago)",
    "%u 次（最近一次约在 %u 小时前）", "%u (última hace aprox. %u h)")
TG_MESSAGE(RECENT_NONE, "0回", "0", "0 次", "0")
TG_MESSAGE(RECENT_UNKNOWN, "計測不足", "Insufficient data", "数据不足", "Datos insuficientes")
TG_MESSAGE(DISABLED_CONDITION, "使わない", "Disabled", "不使用", "Sin usar")
TG_MESSAGE(AT_LEAST, "%u%s以上", "≥%u%s", "至少 %u%s", "≥%u%s")
TG_MESSAGE(COUNT_UNIT, "回", " detections", " 次", " detecciones")
TG_MESSAGE(MINUTE_UNIT, "分", " min", " 分钟", " min")
TG_MESSAGE(ALL_DAY, "終日", "All day", "全天", "Todo el día")
TG_MESSAGE(NEXT_DAY, "翌日", "next day ", "次日 ", "día siguiente ")
TG_MESSAGE(ON, "オン", "On", "开启", "Activado")
TG_MESSAGE(OFF, "オフ", "Off", "关闭", "Desactivado")
TG_MESSAGE(AUTO_ON, "自動通知：オン", "Automatic notifications: on", "自动通知：开启", "Notificaciones automáticas: activadas")
TG_MESSAGE(AUTO_OFF, "自動通知：オフ", "Automatic notifications: off", "自动通知：关闭", "Notificaciones automáticas: desactivadas")
TG_MESSAGE(ALL_CONDITIONS, "すべて満たす", "All conditions", "满足全部", "Todas las condiciones")
TG_MESSAGE(ANY_CONDITION, "どれかを満たす", "Any condition", "满足任一", "Cualquier condición")
TG_MESSAGE(RULES,
    "🔔 通知の設定\n%s\n時間帯：%s（日本時間）\n横切り：%s\n動き：%s\n呼吸の候補：%s\n動きなし合計：%s\n動きなし連続：%s\n対象：%s\n組み合わせ：%s\n終了時の集計：%s\n※自動通知オン時、条件成立で時間帯ごと1回",
    "🔔 Notification settings\n%s\nSchedule: %s (JST)\nCrossing: %s\nMotion: %s\nPossible breathing: %s\nTotal inactivity: %s\nContinuous inactivity: %s\nDetections: %s\nMatch: %s\nEnd summary: %s\nWhen enabled, one alert is sent per time window.",
    "🔔 通知设置\n%s\n时段：%s（日本时间）\n穿越：%s\n活动：%s\n疑似呼吸：%s\n累计无活动：%s\n连续无活动：%s\n检测项：%s\n组合：%s\n时段结束汇总：%s\n开启自动通知后，每个时段最多发送一次条件通知。",
    "🔔 Ajustes de notificaciones\n%s\nHorario: %s (JST)\nCruce: %s\nMovimiento: %s\nPosible respiración: %s\nInactividad total: %s\nInactividad continua: %s\nDetecciones: %s\nCombinación: %s\nResumen al final: %s\nSi se activan, se envía un aviso por horario.")
TG_MESSAGE(TRAVEL_STATE, "🧳 旅行モード：%s", "🧳 Travel mode: %s", "🧳 旅行模式：%s", "🧳 Modo viaje: %s")
TG_MESSAGE(TRAVEL_ON,
    "🧳 旅行モード：オン\n動きなし通知：休止中\n再開予定：%04d-%02d-%02d %02d:%02d（日本時間）\n休止・再開のお知らせ：%s",
    "🧳 Travel mode: on\nInactivity alerts: paused\nResumes: %04d-%02d-%02d %02d:%02d (JST)\nPause and resume notices: %s",
    "🧳 旅行模式：开启\n无活动通知：暂停中\n预计恢复：%04d-%02d-%02d %02d:%02d（日本时间）\n暂停与恢复通知：%s",
    "🧳 Modo viaje: activado\nAvisos de inactividad: en pausa\nReanudación: %04d-%02d-%02d %02d:%02d (JST)\nAvisos de pausa y reanudación: %s")
TG_MESSAGE(NO_SIGNALS, "選択なし", "None selected", "未选择", "Sin selección")
TG_MESSAGE(SIGNAL_SEPARATOR, "・", ", ", "、", ", ")
TG_MESSAGE(CROSSING, "横切り", "Crossing", "穿越", "Cruce")
TG_MESSAGE(MOTION, "動き", "Motion", "活动", "Movimiento")
TG_MESSAGE(BREATHING, "呼吸の候補", "Possible breathing", "疑似呼吸", "Posible respiración")
TG_MESSAGE(TEST_NOTICE,
    "mamorimiのテスト通知です。ダッシュボードで受信を確認してください。",
    "This is a mamorimi test notification. Confirm receipt on the dashboard.",
    "这是一条 mamorimi 测试通知。请在仪表板中确认收到。",
    "Esta es una notificación de prueba de mamorimi. Confirma la recepción en el panel.")
TG_MESSAGE(PREVIOUS_DESTINATION,
    "mamorimi｜通知先がこのチャットから変更されます。\nこの表示のあと、新しいチャットへテスト通知を送って登録します。\n心当たりがない場合は、本体のダッシュボードで通知先を確認してください。",
    "mamorimi | The notification destination is changing from this chat.\nIf you did not request this, check the destination on the device dashboard.",
    "mamorimi｜通知接收方将从本聊天切换。\n如果你未操作，请在设备仪表板中检查接收聊天。",
    "mamorimi | Se cambiará el destinatario de las notificaciones de este chat.\nSi no lo solicitaste, revisa el destinatario en el panel del dispositivo.")
TG_MESSAGE(RESTART,
    "🔄 mamorimi｜本体が再起動し、計測を再開しました。\n%04d/%02d/%02d %02d:%02d（日本時間）\n🟢 Wi-Fi・時刻・計測：準備OK\n記録は起動後から。停止中の活動は不明です。\n通知条件・旅行モード：保存済み",
    "🔄 mamorimi | Device restarted and monitoring resumed.\n%04d/%02d/%02d %02d:%02d (JST)\n🟢 Wi-Fi, clock and monitoring ready\nRecords start at boot. Activity while offline is unknown.\nNotification rules and travel mode restored.",
    "🔄 mamorimi｜设备已重启并恢复监测。\n%04d/%02d/%02d %02d:%02d（日本时间）\n🟢 Wi-Fi、时间和监测均已就绪\n记录从启动后开始，停机期间活动未知。\n通知规则和旅行模式已恢复。",
    "🔄 mamorimi | El dispositivo se reinició y reanudó la monitorización.\n%04d/%02d/%02d %02d:%02d (JST)\n🟢 Wi-Fi, hora y monitorización listos\nEl registro empieza al arrancar. Se desconoce la actividad durante la desconexión.\nReglas y modo viaje restaurados.")
TG_MESSAGE(WINDOW_SUMMARY, "📊 時間帯の集計", "📊 Scheduled summary", "📊 时段汇总", "📊 Resumen del horario")
TG_MESSAGE(ALERT_HOURS, "\n時間帯 %s（日本時間）", "\nSchedule %s (JST)", "\n时段 %s（日本时间）", "\nHorario %s (JST)")
TG_MESSAGE(ALERT_COUNT, "\n%s %lu回（最終 %s・確認 %lu分）", "\n%s ×%lu (last %s, observed %lu min)",
    "\n%s %lu次（最后 %s，监测 %lu分钟）", "\n%s ×%lu (última %s, observado %lu min)")
TG_MESSAGE(ALERT_DURATION, "\n%s · 連続 %s", "\n%s · Inactive for %s", "\n%s · 连续 %s", "\n%s · Inactividad de %s")
TG_MESSAGE(HIT_NOTICE, "反応がありました", "Activity detected", "检测到活动", "Actividad detectada")
TG_MESSAGE(IDLE_NOTICE, "反応がありません", "No activity detected", "未检测到活动", "Sin actividad detectada")
TG_MESSAGE(RULE_MATCH, "🔔 通知条件に該当", "🔔 Notification rule matched", "🔔 满足通知条件", "🔔 Se cumplió una regla de notificación")
TG_MESSAGE(WINDOW_ALL_DAY, "・終日", " · All day", " · 全天", " · Todo el día")
TG_MESSAGE(AUTOMATIC_NOTICE,
    "mamorimi｜%s\n時間帯 %02u:%02u〜%02u:%02u（JST）%s\n横切り %lu回（最終 %s・確認 %lu分）\n呼吸の候補 %lu回（最終 %s・確認 %lu分）\n動き %lu回（最終 %s・確認 %lu分）\n動きなし（%s）時間帯内の合計 %lu分／連続 %lu分（確認 %lu分）",
    "mamorimi | %s\nSchedule %02u:%02u–%02u:%02u (JST)%s\nCrossing: %lu (last %s, monitored %lu min)\nPossible breathing: %lu (last %s, monitored %lu min)\nMotion: %lu (last %s, monitored %lu min)\nInactivity (%s): %lu min in this window / %lu min continuous (monitored %lu min)",
    "mamorimi｜%s\n时段 %02u:%02u–%02u:%02u（日本时间）%s\n穿越 %lu 次（最后 %s，监测 %lu 分钟）\n疑似呼吸 %lu 次（最后 %s，监测 %lu 分钟）\n活动 %lu 次（最后 %s，监测 %lu 分钟）\n无活动（%s）：本时段累计 %lu 分钟／连续 %lu 分钟（监测 %lu 分钟）",
    "mamorimi | %s\nHorario %02u:%02u–%02u:%02u (JST)%s\nCruce: %lu (último %s, observado %lu min)\nPosible respiración: %lu (última %s, observada %lu min)\nMovimiento: %lu (último %s, observado %lu min)\nInactividad (%s): %lu min en este horario / %lu min continuos (observada %lu min)")
TG_MESSAGE(TRAVEL_ENDED,
    "🧳 旅行モードが終了しました。\n動きなしの計時を再開",
    "🧳 Travel mode ended.\nInactivity timing resumed.",
    "🧳 旅行模式已结束。\n已恢复无活动计时。",
    "🧳 Modo viaje finalizado.\nSe reanudó el conteo de inactividad.")
TG_MESSAGE(TRAVEL_STARTED,
    "🧳 旅行モードを設定しました。\n動きなし通知：休止\n再開予定 %04d/%02d/%02d %02d:%02d（日本時間）",
    "🧳 Travel mode enabled.\nInactivity alerts paused.\nResumes %04d/%02d/%02d %02d:%02d (JST)",
    "🧳 已开启旅行模式。\n无活动通知已暂停。\n预计恢复 %04d/%02d/%02d %02d:%02d（日本时间）",
    "🧳 Modo viaje activado.\nAvisos de inactividad en pausa.\nReanudación %04d/%02d/%02d %02d:%02d (JST)")
TG_MESSAGE(STATUS_ERROR, "状態を表示できませんでした。もう一度「状態を確認」を押してください。",
    "Couldn't display the status. Press “Check status” again.", "无法显示状态，请再次点击“查看状态”。",
    "No se pudo mostrar el estado. Pulsa «Consultar estado» de nuevo.")
TG_MESSAGE(LIMITS,
    "🎚️ 基準\n横切り：%u\n動き：%u\n呼吸の候補：%u",
    "🎚️ Thresholds\nCrossing: %u\nMotion: %u\nPossible breathing: %u",
    "🎚️ 阈值\n穿越：%u\n活动：%u\n疑似呼吸：%u",
    "🎚️ Umbrales\nCruce: %u\nMovimiento: %u\nPosible respiración: %u")
TG_MESSAGE(CHANGES, "📝 変更内容", "📝 Review changes", "📝 查看更改", "📝 Revisar cambios")
TG_MESSAGE(SETTINGS, "⚙️ 設定", "⚙️ Settings", "⚙️ 设置", "⚙️ Ajustes")
TG_MESSAGE(RULES_RESET, "\n変えた通知だけ、ゼロから数え直します。", "\nOnly changed alerts restart.",
    "\n仅重新计算已修改的通知。", "\nSolo se reinician los avisos modificados.")
TG_MESSAGE(HIT, "反応があったら", "When activity is detected", "检测到反应时", "Al detectar actividad")
TG_MESSAGE(IDLE, "反応がなかったら", "When there is no activity", "没有反应时", "Si no hay actividad")
TG_MESSAGE(REPORT, "終了時の集計", "End summary", "时段汇总", "Resumen final")
TG_MESSAGE(PAUSE, "除外時間", "Pause", "暂停时段", "Pausa")
TG_MESSAGE(EDIT_HIT, "\nどれかが指定回数に達したら、時間帯に1回だけ通知。", "\nOnce per period when any count is reached.",
    "\n任一项达到指定次数时，每时段只通知一次。", "\nUn aviso por periodo al alcanzar cualquier recuento.")
TG_MESSAGE(EDIT_IDLE, "\n同じ無反応で1回通知。Wi-Fi切断や計測の途切れは復帰確認を含め5分まで一時停止。反応があれば数え直します。5分を超えると数え直し、中断を通知します（1日1回まで）。",
    "\nOne alert per quiet period. Wi-Fi loss or missing measurements pause the timer for up to 5 min including recovery. Activity resets it. Longer gaps reset it and trigger an interruption alert at most once a day.",
    "\n每次无反应只通知一次。Wi-Fi 断开或测量中断时暂停计时，含恢复最多5分钟。有活动时重新计时。超过5分钟则重新计时并发送中断通知，每天最多一次。",
    "\nUn aviso por periodo sin actividad. Sin wifi o sin mediciones, el contador se pausa hasta 5 min, incluida la recuperación. La actividad lo reinicia. Si la pausa supera los 5 min, se reinicia y se avisa como máximo una vez al día.")
TG_MESSAGE(INTERRUPTION,
    "⚠️ mamorimi｜計測が中断しました\n中断時間（復帰確認を含む） 少なくとも%lu時間%02lu分%02lu秒\n中断前の無反応時間 %lu時間%02lu分%02lu秒\n5分を超えたため、無反応の時間をリセットしました。",
    "⚠️ mamorimi | Measurement interrupted\nInterruption including recovery, at least %luh %02lum %02lus\nPrevious quiet time %luh %02lum %02lus\nThe pause exceeded 5 minutes, so the inactivity timer was reset.",
    "⚠️ mamorimi｜测量中断\n中断时间（含恢复）至少%lu小时%02lu分%02lu秒\n中断前无反应时间 %lu小时%02lu分%02lu秒\n中断超过5分钟，无反应计时已清零。",
    "⚠️ mamorimi | Medición interrumpida\nInterrupción con recuperación de al menos %lu h %02lu min %02lu s\nTiempo previo sin actividad %lu h %02lu min %02lu s\nLa pausa superó los 5 minutos y se reinició el contador de inactividad.")
TG_MESSAGE(HISTORY_RAW, "\n履歴は除外時間も含みます。", "\nHistory includes pauses.", "\n记录包括暂停时段。", "\nEl historial incluye las pausas.")
TG_MESSAGE(LEGACY, "\n以前の通知設定を使用中", "\nPrevious alert settings in use", "\n正在使用旧通知设置", "\nSe usan los ajustes anteriores")
TG_MESSAGE(CONVERT, "新しい設定を確認", "Review new settings", "查看新设置", "Ver ajustes nuevos")
TG_MESSAGE(SWITCH, "\n適用すると合計と組み合わせを終了し、別々に通知します。反応後は無反応を数え直します。", "\nApplying removes totals and combined rules. Alerts will be independent. Activity restarts the timer.",
    "\n应用后取消累计和组合条件，两种通知各自发送。出现反应会重新计时。", "\nAplicar elimina totales y reglas combinadas. Los avisos serán independientes. La actividad reinicia el contador.")
TG_MESSAGE(MORNING, "朝 6〜12時", "Morning 06–12", "上午 6–12 时", "Mañana 06–12")
TG_MESSAGE(DURATION, "%u時間%02u分", "%u h %02u min", "%u小时%02u分", "%u h %02u min")
TG_MESSAGE(HOUR_CHOICE, "%u時間", "%u h", "%u小时", "%u h")
TG_MESSAGE(PLAN_TITLE, "🔔 通知の設定（日本時間）", "🔔 Alerts (JST)", "🔔 通知设置（日本时间）", "🔔 Avisos (JST)")
TG_MESSAGE(IDLE_EXAMPLE, "\n例　最後の反応 %02u:%02u → 通知 %02u:%02u（＋%u日）",
    "\nExample · Last activity %02u:%02u → alert %02u:%02u (+%u days)",
    "\n示例　最后反应 %02u:%02u → 通知 %02u:%02u（＋%u天）",
    "\nEjemplo · Última actividad %02u:%02u → aviso %02u:%02u (+%u días)")
TG_MESSAGE(EMPTY_WINDOW, "見守る時間がすべて除外されています。", "The pause covers the whole period.", "暂停覆盖了整个监测时段。", "La pausa cubre todo el horario.")
TG_MESSAGE(TARGETS, "検知対象", "Signals", "检测对象", "Señales")
TG_MESSAGE(TARGET_COUNTS, "検知対象と回数", "Signals and counts", "检测对象与次数", "Señales y recuentos")
TG_MESSAGE(WHEN, "見守る時間帯", "Monitoring hours", "监测时段", "Horario")
TG_MESSAGE(IDLE_TIME, "通知までの時間", "Inactivity duration", "无反应时长", "Tiempo sin actividad")
TG_MESSAGE(REPEAT, "再通知", "Repeat", "再次通知", "Repetición")
TG_MESSAGE(ONCE, "時間帯ごとに1回", "Once per period", "每时段一次", "Una vez por horario")
TG_MESSAGE(REPEAT_HELP, "\n通知後は間隔を空けてから、新しい反応をゼロから数えます。", "\nAfter each alert, wait before counting new activity from zero.", "\n通知后等待指定时间，再从零开始统计新反应。", "\nTras cada aviso, se espera el intervalo y se vuelve a contar actividad nueva desde cero.")
TG_MESSAGE(REPEAT_PERIOD, "%u分", "%u min", "%u分钟", "%u min")
TG_MESSAGE(NO_PAUSE, "除外なし", "No pause", "不排除", "Sin pausa")
TG_MESSAGE(EDIT_PAUSE, "除外時間を指定", "Set pause", "设置排除时段", "Definir pausa")
TG_MESSAGE(PROMPT_PAUSE, "除外を始める時刻を返信（日本時間）。例 0200", "Reply with the pause start time (JST), e.g. 0200.", "请回复排除开始时间（日本时间），如 0200。", "Indica el inicio de la pausa (JST), por ejemplo 0200.")
TG_MESSAGE(PROMPT_END, "開始 %02u:%02u。終了時刻を返信（日本時間）。例 2200", "Start %02u:%02u. Reply with the end time (JST), e.g. 2200.", "开始 %02u:%02u。请回复结束时间（日本时间），如 2200。", "Inicio %02u:%02u. Indica la hora final (JST), por ejemplo 2200.")
TG_MESSAGE(PROMPT_PAUSE_END, "除外開始 %02u:%02u。再開時刻を返信（日本時間）。例 0300", "Pause from %02u:%02u. Reply with the resume time (JST), e.g. 0300.", "从 %02u:%02u 暂停。请回复恢复时间（日本时间），如 0300。", "Pausa desde %02u:%02u. Indica cuándo reanudar (JST), por ejemplo 0300.")
TG_MESSAGE(PROMPT_REPEAT, "何分空けますか？ 例 15（1〜4320分）", "Reply with the gap in minutes, e.g. 15 (1–4320).", "请回复间隔分钟数，如 15（1–4320）。", "Indica los minutos entre avisos, por ejemplo 15 (1–4320).")
TG_MESSAGE(INACTIVITY_RESET, "\n動きなしの計時をゼロから開始します。件数条件と終了時集計は続きます。",
    "\nInactivity timing restarts at zero. Counts and end-of-window summaries continue.",
    "\n无活动时长从零重新计时。次数统计和时段结束汇总继续。",
    "\nEl conteo de inactividad vuelve a cero. Los recuentos y los resúmenes al final del horario siguen activos.")
TG_MESSAGE(APPLY, "適用", "Apply", "应用", "Aplicar")
TG_MESSAGE(BACK, "↩ 戻る", "↩ Back", "↩ 返回", "↩ Volver")
TG_MESSAGE(CHECK_STATUS, "状態を確認", "Check status", "查看状态", "Consultar estado")
TG_MESSAGE(TRAVEL_MODE, "旅行モード", "Travel mode", "旅行模式", "Modo viaje")
TG_MESSAGE(RULES_BUTTON, "通知設定", "Notification rules", "通知规则", "Reglas de notificación")
TG_MESSAGE(LIMITS_BUTTON, "基準", "Thresholds", "阈值", "Umbrales")
TG_MESSAGE(AUTO_TOGGLE, "自動通知 オン／オフ", "Toggle automatic notifications", "开关自动通知", "Activar o desactivar avisos")
TG_MESSAGE(HOURS, "時間帯を変更", "Change schedule", "更改时段", "Cambiar horario")
TG_MESSAGE(CROSSING_COUNT, "横切りの回数", "Crossing count", "穿越次数", "Número de cruces")
TG_MESSAGE(MOTION_COUNT, "動きの回数", "Motion count", "活动次数", "Número de movimientos")
TG_MESSAGE(BREATHING_COUNT, "呼吸の候補の回数", "Possible breathing count", "疑似呼吸次数", "Número de señales de posible respiración")
TG_MESSAGE(STREAK, "時間を自分で決める", "Custom duration", "自定义时长", "Duración personalizada")
TG_MESSAGE(SUMMARY_TOGGLE, "終了時集計 オン／オフ", "Toggle end summary", "开关时段结束汇总", "Activar o desactivar el resumen")
TG_MESSAGE(REVIEW, "内容を確認", "Review", "查看更改", "Revisar")
TG_MESSAGE(RESUME_AT, "再開日時", "Resume date and time", "恢复日期和时间", "Fecha y hora de reanudación")
TG_MESSAGE(RESUME_NOW, "今すぐ再開", "Resume now", "立即恢复", "Reanudar ahora")
TG_MESSAGE(ANNOUNCE, "休止・再開のお知らせ", "Notify when pausing and resuming", "暂停与恢复通知", "Avisos de pausa y reanudación")
TG_MESSAGE(CANCEL, "✕ キャンセル", "✕ Cancel", "✕ 取消", "✕ Cancelar")
TG_MESSAGE(PROMPT_COUNT, "通知する回数（1〜10000）を返信。", "Reply with the count (1–10000).",
    "请回复次数（1–10000）。", "Responde con el recuento (1–10000).")
TG_MESSAGE(PROMPT_STREAK, "数字だけなら分です。例 3、12時間、06:30。1分〜72時間（72:00）。", "Reply in minutes, e.g. 3, or use 12h or 06:30. Range 1 min to 72 h (72:00).", "请回复分钟数，如 3，也可输入 12小时 或 06:30。范围1分钟至72小时（72:00）。", "Indica minutos, p. ej. 3, o escribe 12h o 06:30. De 1 min a 72 h (72:00).")
TG_MESSAGE(STREAK_ALL_DAY, "終日にするか、時間を短くしてください。", "Choose all day or a shorter duration.",
    "请选择全天或缩短时长。", "Elige todo el día o reduce la duración.")
TG_MESSAGE(PROMPT_HOURS, "開始時刻を返信（日本時間）。例 0700 または 7:00", "Reply with the start time (JST), e.g. 0700 or 7:00.", "请回复开始时间（日本时间），如 0700 或 7:00。", "Indica la hora de inicio (JST), por ejemplo 0700 o 7:00.")
TG_MESSAGE(PROMPT_DATE, "再開日時を返信（日本時間）。例 2026-12-04 18:00。",
    "Reply with the resume date and time (JST), e.g. 2026-12-04 18:00.",
    "请回复恢复日期和时间（日本时间），如 2026-12-04 18:00。",
    "Responde con la fecha y hora de reanudación (JST), p. ej. 2026-12-04 18:00.")
TG_MESSAGE(PROMPT_WALK, "横切りの基準（1〜3000の整数）を返信。", "Reply with the crossing threshold (whole number, 1–3000).",
    "请回复穿越阈值（1–3000 的整数）。", "Responde con el umbral de cruce (número entero de 1 a 3000).")
TG_MESSAGE(PROMPT_MOTION, "動きの基準（1〜3000の整数）を返信。", "Reply with the motion threshold (whole number, 1–3000).",
    "请回复活动阈值（1–3000 的整数）。", "Responde con el umbral de movimiento (número entero de 1 a 3000).")
TG_MESSAGE(PROMPT_BREATH, "呼吸の候補の基準（1〜1000000の整数）を返信。", "Reply with the breathing threshold (whole number, 1–1000000).",
    "请回复疑似呼吸阈值（1–1000000 的整数）。", "Responde con el umbral de respiración (número entero de 1 a 1000000).")
TG_MESSAGE(OPERATOR, "操作担当", "Operator", "操作人员", "Persona autorizada")
TG_MESSAGE(FAMILY, "家族", "Family member", "家人", "Familiar")
TG_MESSAGE(APPROVAL_NEEDED,
    "本体のダッシュボードで操作申請を確認し、許可してください。",
    "Review and approve this access request on the device dashboard.",
    "请在设备仪表板中查看并批准操作申请。",
    "Revisa y aprueba esta solicitud de acceso en el panel del dispositivo.")
TG_MESSAGE(REMOTE_BUSY,
    "別の家族が設定中です。操作の終了後に /settings を送ってください。",
    "Another family member is editing. Send /settings after they finish.",
    "另一位家人正在设置。请在其完成后发送 /settings。",
    "Otro familiar está editando. Envía /settings cuando termine.")
TG_MESSAGE(CANCELED, "✕ キャンセルしました。", "✕ Canceled.", "✕ 已取消。", "✕ Cancelado.")
TG_MESSAGE(EXPIRED,
    "このボタンは期限切れです。/settings から開き直してください。",
    "This button has expired. Reopen it with /settings.",
    "此按钮已过期，请通过 /settings 重新打开。",
    "Este botón caducó. Vuelve a abrirlo con /settings.")
TG_MESSAGE(RULES_INVALID, "反応を1つ以上選んでください。", "Select a detection for each enabled alert.",
    "请为每项开启的通知选择至少一种反应。", "Elige una detección para cada aviso activo.")
TG_MESSAGE(APPLIED, "✅ 反映しました。", "✅ Changes applied.", "✅ 已应用更改。", "✅ Cambios aplicados.")
TG_MESSAGE(REOPEN,
    "設定または時刻の状態が変わりました。/settings から最新の設定を開き直してください。",
    "Settings or clock status changed. Use /settings to open the latest settings.",
    "设置或时间状态已变化，请使用 /settings 打开最新设置。",
    "Cambiaron los ajustes o el estado del reloj. Usa /settings para abrir los ajustes actuales.")
TG_MESSAGE(SAVE_ERROR,
    "保存できませんでした。再開日時や本体の状態を確認して、もう一度適用してください。",
    "Couldn't save. Check the resume time and device status, then apply again.",
    "无法保存。请检查恢复时间和设备状态，然后再次应用。",
    "No se pudo guardar. Comprueba la hora de reanudación y el estado del dispositivo y vuelve a aplicar.")
TG_MESSAGE(INPUT_ERROR, "入力範囲や書式を確認してください。", "Check the input range and format.",
    "请检查输入范围和格式。", "Comprueba el intervalo y el formato de la entrada.")
TG_MESSAGE(COMMAND_HELP, "設定は /settings、状態確認は /status を送ってください。",
    "Send /settings for settings or /status to check the status.", "发送 /settings 打开设置，或发送 /status 查看状态。",
    "Envía /settings para abrir los ajustes o /status para consultar el estado.")
TG_MESSAGE(CHOOSE_BUTTON, "mamorimi\nボタンを選んでください。", "mamorimi\nChoose an action.", "mamorimi\n请选择操作。", "mamorimi\nElige una acción.")
TG_MESSAGE(STATUS_ONLY, "mamorimi\n下のボタンで本体の状態を確認できます。", "mamorimi\nUse the button below to check the device status.",
    "mamorimi\n点击下方按钮可查看设备状态。", "mamorimi\nUsa el botón de abajo para consultar el estado del dispositivo.")
