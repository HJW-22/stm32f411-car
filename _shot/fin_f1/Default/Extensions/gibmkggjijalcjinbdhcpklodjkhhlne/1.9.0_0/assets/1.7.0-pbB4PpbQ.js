const e=`<!-- lang:en -->

> _"Given enough eyeballs, all bugs are shallow." — Eric S. Raymond, 《The Cathedral and the Bazaar》_

### What's New

- **Insert saved prompts with \`/\`**: Type \`/\` in the Gemini composer to search your saved prompts by name, preview one, and drop it in from the keyboard. It now has its own switch, so it keeps working even if you hide the Prompt Manager ball.
- **Name the speakers in your exports**: Replace the default User and AI labels with your own names. The change applies to Markdown, PDF, and image exports, and it's remembered.
- **Use your prompts as Markdown headings** _(off by default)_: Each turn is titled by the question you actually asked instead of a generic turn number.
- **One-click sanitized diagnostics**: The popup can generate a diagnostics report with no conversations, accounts, or links in it — copy it as Markdown or download it as JSON when filing an issue.
- **Reading width now covers Claude artifacts**: Claude · Comfortable Reading Width extends into Claude's document artifact panels. If you already had it on, tap "Grant required site access" in the Plugin Manager once.
- **The popup remembers where you were**: Reopening the popup returns you to the same spot in the settings list instead of snapping back to the top.
- **A proper Safari installer**: The macOS download now opens a designed installer window — drag Voyager to Applications, with the upgrade guide right there.

### Fixes

- **Bookmarks and stars stay on the right message**: The timeline now follows Gemini's own message identities, so reloading a long conversation no longer shifts stars, timestamps, forks, or highlights — and un-starring no longer removes the wrong bookmark.
- **Drive backup folder renamed to Voyager Data**: An existing folder is renamed in place — nothing is moved, copied, or deleted. Voyager now finds it by a hidden marker, so you can rename or move it anywhere in Drive without breaking sync.
- **Prompts with duplicate names survive import and sync**: Same-named prompts are no longer dropped or overwritten when importing or syncing from Drive, and duplicates are flagged so you can rename them.
- **No more blank prompts from the send shortcut**: With Cmd/Ctrl+Enter to send turned on, pressing the shortcut while a file is still uploading no longer fires off an empty prompt — it waits for the upload to finish.
- **Mermaid, all around**: PDF and image exports now contain the rendered diagram instead of its source, diagrams follow Gemini's light or dark theme, they render when Gemini's interface is in Japanese, Korean, Arabic and more, and common syntax slips are repaired automatically.
- **More reliable watermark removal**: Watermarks on dark backgrounds and hard-to-detect ones are now handled, and switching the setting takes effect immediately in Gemini tabs that are already open.
- **Sturdier folders**: A briefly missing sidebar no longer strands you in a floating panel with a button you can't dismiss, and the folder panel no longer appears twice.
- **Usage indicator refreshes again**: A new usage bucket from Gemini no longer causes the whole response to be discarded; the pill updates from any conversation and keeps multi-account scope.
- **And more**: Deep Research report exports are back in the menu, Firefox account isolation no longer stalls, slash prompts follow your accent color, the cloud sync panel shows a clearer platform card, and the Claude usage bar plugin has been retired.

<!-- lang:zh -->

> _「只要眼睛足够多，bug 就无所遁形。」——埃里克·雷蒙德，《大教堂与集市》_

### 新功能

- **用 \`/\` 快速插入提示词**：在 Gemini 输入框输入 \`/\` 就能按名称搜索已保存的提示词，预览后用键盘直接插入。现在它有了独立开关，即使隐藏提示词悬浮球也能继续使用。
- **导出可自定义称呼**：把默认的「用户」和「AI」换成你自己的称呼，Markdown、PDF、图片导出都会生效，设置会被记住。
- **用提问作 Markdown 标题** _（默认关闭）_：每一轮的标题变成你实际问的那句话，而不是「第 N 轮」。
- **一键生成脱敏诊断报告**：弹窗可以生成一份不含对话、账号和链接的诊断信息，提 issue 时复制为 Markdown 或下载为 JSON 即可。
- **阅读宽度覆盖 Claude 文档面板**：「Claude · 舒适阅读宽度」现在也作用于 Claude 的文档 artifact。已经开启的用户，请在插件管理中点一次「授予所需站点权限」。
- **弹窗记住浏览位置**：重新打开弹窗会回到上次停留的设置位置，不再跳回顶部。
- **Safari 安装器焕新**：macOS 安装包打开后是设计过的安装窗口，把 Voyager 拖进「应用程序」即可，升级指南就在旁边。

### 修复

- **书签和星标不再错位**：时间轴改用 Gemini 自己的消息标识，重新加载长对话后星标、时间戳、分支和高亮都会停在正确的消息上，取消星标也不会误删其它书签。
- **Drive 备份文件夹更名为 Voyager Data**：已有文件夹会就地重命名，不移动、不复制、不删除任何文件。之后 Voyager 通过隐藏标记识别它，你可以在 Drive 里随意改名或移动而不影响同步。
- **重名提示词不再在导入和同步中丢失**：导入或从 Drive 同步时，同名提示词不会再被丢弃或覆盖，重复项会被标出来提醒你改名。
- **快捷键不再发出空白提示词**：开启「⌘/Ctrl+Enter 发送」后，文件还在上传时按快捷键不会再发出一条空白提示词，而是等上传完成。
- **Mermaid 全面修复**：PDF 和图片导出现在包含渲染后的图表而不是源码，图表跟随 Gemini 的浅色或深色主题，日语、韩语、阿拉伯语等界面下也能正常渲染，常见的语法小毛病会自动修正。
- **水印去除更可靠**：深色背景上的水印和难以识别的水印现在也能去掉，切换开关会立刻在已打开的 Gemini 标签页生效。
- **文件夹更稳**：侧边栏短暂消失不会再把你甩进浮动面板并留下关不掉的按钮，也不会出现两个重复的文件夹面板。
- **用量指示恢复刷新**：Gemini 新增的用量分段不再导致整份数据被丢弃，在任意对话里都能正常刷新，多账户范围也得以保留。
- **其它**：Deep Research 报告菜单里的导出入口恢复，Firefox 上的账户隔离不再卡住，slash 提示词跟随你的强调色，云同步面板换成更清晰的平台卡片，Claude 用量条插件已退役。

<!-- lang:zh_TW -->

> _「只要眼睛夠多，bug 就無所遁形。」——艾瑞克·雷蒙德，《大教堂與市集》_

### 新功能

- **用 \`/\` 快速插入提示詞**：在 Gemini 輸入框輸入 \`/\` 就能依名稱搜尋已儲存的提示詞，預覽後用鍵盤直接插入。現在它有了獨立開關，即使隱藏提示詞浮動球也能繼續使用。
- **匯出可自訂稱呼**：把預設的「使用者」和「AI」換成你自己的稱呼，Markdown、PDF、圖片匯出都會生效，設定會被記住。
- **用提問作 Markdown 標題** _（預設關閉）_：每一輪的標題變成你實際問的那句話，而不是「第 N 輪」。
- **一鍵產生去識別化診斷報告**：彈出視窗可以產生一份不含對話、帳號與連結的診斷資訊，回報問題時複製為 Markdown 或下載為 JSON 即可。
- **閱讀寬度涵蓋 Claude 文件面板**：「Claude · 舒適閱讀寬度」現在也作用於 Claude 的文件 artifact。已經啟用的用戶，請在外掛管理中點一次「授予所需網站權限」。
- **彈出視窗記住瀏覽位置**：重新開啟彈出視窗會回到上次停留的設定位置，不再跳回頂部。
- **Safari 安裝程式煥新**：macOS 安裝檔開啟後是設計過的安裝視窗，把 Voyager 拖進「應用程式」即可，升級指南就在旁邊。

### 修復

- **書籤與星號不再錯位**：時間軸改用 Gemini 自己的訊息識別，重新載入長對話後星號、時間戳、分支與重點標註都會停在正確的訊息上，取消星號也不會誤刪其它書籤。
- **Drive 備份資料夾更名為 Voyager Data**：既有資料夾會原地重新命名，不移動、不複製、不刪除任何檔案。之後 Voyager 透過隱藏標記識別它，你可以在 Drive 裡任意改名或移動而不影響同步。
- **同名提示詞不再於匯入與同步中遺失**：匯入或從 Drive 同步時，同名提示詞不會再被丟棄或覆蓋，重複項會被標示出來提醒你改名。
- **快捷鍵不再送出空白提示詞**：開啟「⌘/Ctrl+Enter 傳送」後，檔案還在上傳時按快捷鍵不會再送出一則空白提示詞，而是等上傳完成。
- **Mermaid 全面修復**：PDF 與圖片匯出現在包含算繪後的圖表而不是原始碼，圖表會跟隨 Gemini 的淺色或深色主題，日語、韓語、阿拉伯語等介面下也能正常算繪，常見的語法小毛病會自動修正。
- **浮水印去除更可靠**：深色背景上的浮水印與難以辨識的浮水印現在也能去除，切換開關會立刻在已開啟的 Gemini 分頁生效。
- **資料夾更穩**：側邊欄短暫消失不會再把你甩進浮動面板並留下關不掉的按鈕，也不會出現兩個重複的資料夾面板。
- **用量指示恢復更新**：Gemini 新增的用量分段不再導致整份資料被丟棄，在任意對話中都能正常更新，多帳戶範圍也得以保留。
- **其它**：Deep Research 報告選單裡的匯出入口恢復，Firefox 上的帳戶隔離不再卡住，slash 提示詞會跟隨你的強調色，雲端同步面板換成更清晰的平台卡片，Claude 用量條外掛已退役。

<!-- lang:ja -->

> _「目玉の数さえ十分あれば、どんなバグも浅い。」——エリック・レイモンド、《伽藍とバザール》_

### 新機能

- **\`/\` で保存済みプロンプトを挿入**：Gemini の入力欄で \`/\` と入力すると、保存したプロンプトを名前で検索し、プレビューしてキーボードだけで挿入できます。専用のスイッチが追加されたので、プロンプトマネージャーのボールを非表示にしても使い続けられます。
- **エクスポートの話者名をカスタマイズ**：既定の「ユーザー」「AI」を好きな名前に置き換えられます。Markdown、PDF、画像エクスポートに反映され、設定は記憶されます。
- **プロンプトを Markdown の見出しに使う** _(既定でオフ)_：各ターンの見出しが、汎用的なターン番号ではなく実際に入力した質問になります。
- **ワンクリックで匿名化された診断情報**：会話・アカウント・リンクを含まない診断レポートをポップアップから生成できます。Issue 報告時に Markdown としてコピー、または JSON としてダウンロードしてください。
- **読みやすい幅が Claude のアーティファクトにも適用**：「Claude · 快適な読み幅」が Claude のドキュメントアーティファクトのパネル内にも適用されます。すでに有効にしている場合は、プラグイン管理で「必要なサイトへのアクセスを許可」を一度タップしてください。
- **ポップアップが表示位置を記憶**：ポップアップを開き直すと、先頭に戻らず前回の設定位置に戻ります。
- **Safari のインストーラーを刷新**：macOS のダウンロードを開くとデザインされたインストーラーウィンドウが表示されます。Voyager を「アプリケーション」にドラッグするだけで、アップグレードガイドもすぐそばにあります。

### 修正

- **ブックマークとスターが正しいメッセージに残る**：タイムラインが Gemini 自身のメッセージ識別子に従うようになり、長い会話を再読み込みしてもスター、タイムスタンプ、フォーク、ハイライトがずれません。スターを外しても別のブックマークが消えることはありません。
- **Drive のバックアップフォルダを Voyager Data に改称**：既存のフォルダはその場で名前が変わるだけで、ファイルの移動・コピー・削除は一切行われません。以降 Voyager は隠しマーカーでフォルダを識別するため、Drive 内で自由に名前を変えたり移動したりしても同期は壊れません。
- **同名のプロンプトがインポートと同期で失われない**：インポート時や Drive からの同期時に、同じ名前のプロンプトが破棄されたり上書きされたりしなくなりました。重複はマークされるので名前を変更できます。
- **送信ショートカットで空のプロンプトが送られない**：「⌘/Ctrl+Enter で送信」を有効にしている場合、ファイルのアップロード中にショートカットを押しても空のプロンプトが送信されず、アップロードの完了を待つようになりました。
- **Mermaid 全般の修正**：PDF と画像エクスポートにソースではなく描画済みの図が含まれるようになり、図は Gemini のライト／ダークテーマに従います。日本語、韓国語、アラビア語などの表示言語でも描画され、よくある構文の小さな誤りは自動的に修復されます。
- **より確実なウォーターマーク除去**：暗い背景上のウォーターマークや検出が難しいものにも対応し、設定の切り替えは開いている Gemini タブに即座に反映されます。
- **フォルダがより安定**：サイドバーが一時的に消えても、閉じられないボタンが残るフローティングパネルに取り残されることはなくなり、フォルダパネルが二重に表示されることもありません。
- **使用量表示が再び更新**：Gemini が追加した新しい使用量区分によって応答全体が破棄されることはなくなり、どの会話からでも更新され、マルチアカウントの範囲も保持されます。
- **その他**：Deep Research のレポートメニューにエクスポート項目が復帰、Firefox のアカウント分離が停止しなくなり、スラッシュプロンプトがアクセントカラーに追従、クラウド同期パネルがより分かりやすいプラットフォームカードになり、Claude 使用量バーのプラグインは廃止されました。

<!-- lang:fr -->

> _« Avec suffisamment d'yeux, tous les bugs sautent aux yeux. » — Eric S. Raymond, 《La Cathédrale et le Bazar》_

### Nouveautés

- **Insérez vos prompts avec \`/\`**: tapez \`/\` dans la zone de saisie de Gemini pour chercher vos prompts enregistrés par leur nom, en prévisualiser un et l'insérer au clavier. La fonction a désormais son propre interrupteur et continue donc de marcher même si vous masquez la bulle du gestionnaire de prompts.
- **Nommez les intervenants dans vos exports**: remplacez les libellés Utilisateur et IA par vos propres noms. Le changement s'applique aux exports Markdown, PDF et image, et il est mémorisé.
- **Vos prompts comme titres Markdown** _(désactivé par défaut)_: chaque tour porte le titre de la question que vous avez réellement posée plutôt qu'un numéro de tour générique.
- **Diagnostic anonymisé en un clic**: le popup peut générer un rapport de diagnostic sans conversations, comptes ni liens — copiez-le en Markdown ou téléchargez-le en JSON pour signaler un problème.
- **La largeur de lecture couvre les artefacts Claude**: Claude · Largeur de lecture confortable s'applique aussi aux panneaux d'artefacts de documents de Claude. Si vous l'aviez déjà activée, touchez une fois « Accorder l'accès au site requis » dans le gestionnaire de plugins.
- **Le popup retient où vous en étiez**: en le rouvrant, vous revenez au même endroit dans la liste des réglages au lieu de remonter en haut.
- **Un vrai programme d'installation Safari**: le téléchargement macOS ouvre désormais une fenêtre d'installation conçue pour — glissez Voyager dans Applications, le guide de mise à niveau est juste à côté.

### Corrections

- **Les signets et étoiles restent sur le bon message**: la timeline suit maintenant les identifiants de message de Gemini, donc recharger une longue conversation ne décale plus les étoiles, horodatages, forks ni surbrillances — et retirer une étoile ne supprime plus le mauvais signet.
- **Dossier de sauvegarde Drive renommé en Voyager Data**: un dossier existant est renommé sur place — rien n'est déplacé, copié ni supprimé. Voyager le retrouve désormais via un marqueur invisible, vous pouvez donc le renommer ou le déplacer n'importe où dans Drive sans casser la synchronisation.
- **Les prompts homonymes survivent à l'import et à la synchro**: les prompts portant le même nom ne sont plus supprimés ni écrasés lors d'un import ou d'une synchronisation Drive, et les doublons sont signalés pour que vous puissiez les renommer.
- **Plus de prompts vides via le raccourci d'envoi**: avec « Cmd/Ctrl+Entrée pour envoyer » activé, appuyer sur le raccourci pendant qu'un fichier est encore en cours d'envoi ne déclenche plus un prompt vide — il attend la fin du téléversement.
- **Mermaid, sur tous les fronts**: les exports PDF et image contiennent désormais le diagramme rendu et non son code source, les diagrammes suivent le thème clair ou sombre de Gemini, ils s'affichent quand l'interface de Gemini est en japonais, coréen, arabe et d'autres langues, et les petites erreurs de syntaxe courantes sont corrigées automatiquement.
- **Suppression de filigrane plus fiable**: les filigranes sur fond sombre et ceux difficiles à détecter sont désormais traités, et changer le réglage prend effet immédiatement dans les onglets Gemini déjà ouverts.
- **Dossiers plus solides**: une barre latérale momentanément absente ne vous laisse plus coincé dans un panneau flottant avec un bouton impossible à fermer, et le panneau de dossiers n'apparaît plus en double.
- **L'indicateur d'utilisation se rafraîchit à nouveau**: un nouveau segment d'utilisation ajouté par Gemini ne fait plus rejeter toute la réponse ; l'indicateur se met à jour depuis n'importe quelle conversation et conserve la portée multi-comptes.
- **Et plus encore**: les exports de rapport Deep Research sont de retour dans le menu, l'isolation des comptes sous Firefox ne bloque plus, les prompts slash suivent votre couleur d'accent, le panneau de synchronisation cloud affiche une carte de plateforme plus claire, et le plugin de barre d'utilisation Claude a été retiré.

<!-- lang:es -->

> _« Con suficientes ojos, todos los errores son evidentes. » — Eric S. Raymond, 《La catedral y el bazar》_

### Novedades

- **Inserta prompts guardados con \`/\`**: escribe \`/\` en el cuadro de Gemini para buscar tus prompts guardados por nombre, previsualizar uno e insertarlo desde el teclado. Ahora tiene su propio interruptor, así que sigue funcionando aunque ocultes la bola del gestor de prompts.
- **Pon nombre a los interlocutores en tus exportaciones**: sustituye las etiquetas Usuario e IA por tus propios nombres. El cambio se aplica a las exportaciones en Markdown, PDF e imagen, y se recuerda.
- **Usa tus prompts como encabezados de Markdown** _(desactivado por defecto)_: cada turno se titula con la pregunta que hiciste realmente en lugar de un número de turno genérico.
- **Diagnóstico anonimizado con un clic**: el popup puede generar un informe de diagnóstico sin conversaciones, cuentas ni enlaces — cópialo en Markdown o descárgalo en JSON al informar de un problema.
- **El ancho de lectura ahora cubre los artefactos de Claude**: Claude · Ancho de lectura cómodo se extiende a los paneles de artefactos de documento de Claude. Si ya lo tenías activado, pulsa una vez «Conceder acceso al sitio requerido» en el gestor de plugins.
- **El popup recuerda dónde estabas**: al reabrirlo vuelves al mismo punto de la lista de ajustes en lugar de saltar al principio.
- **Un instalador de Safari en condiciones**: la descarga para macOS abre ahora una ventana de instalación diseñada — arrastra Voyager a Aplicaciones, con la guía de actualización justo al lado.

### Correcciones

- **Los marcadores y estrellas se quedan en el mensaje correcto**: la línea de tiempo sigue ahora los identificadores de mensaje de Gemini, así que recargar una conversación larga ya no desplaza estrellas, marcas de tiempo, bifurcaciones ni resaltados, y quitar una estrella ya no borra el marcador equivocado.
- **La carpeta de copia de Drive pasa a llamarse Voyager Data**: una carpeta existente se renombra en el sitio — no se mueve, copia ni elimina nada. Voyager ahora la localiza por un marcador oculto, así que puedes renombrarla o moverla a cualquier parte de Drive sin romper la sincronización.
- **Los prompts con nombres repetidos sobreviven a la importación y la sincronización**: los prompts con el mismo nombre ya no se descartan ni se sobrescriben al importar o sincronizar desde Drive, y los duplicados se señalan para que puedas renombrarlos.
- **Se acabaron los prompts en blanco con el atajo de envío**: con «Cmd/Ctrl+Intro para enviar» activado, pulsar el atajo mientras un archivo aún se está subiendo ya no envía un prompt vacío: espera a que termine la subida.
- **Mermaid, en todos los frentes**: las exportaciones a PDF e imagen contienen ahora el diagrama renderizado en lugar de su código, los diagramas siguen el tema claro u oscuro de Gemini, se renderizan cuando la interfaz de Gemini está en japonés, coreano, árabe y más idiomas, y los fallos de sintaxis más comunes se reparan automáticamente.
- **Eliminación de marca de agua más fiable**: ahora se manejan las marcas de agua sobre fondos oscuros y las difíciles de detectar, y cambiar el ajuste surte efecto de inmediato en las pestañas de Gemini ya abiertas.
- **Carpetas más robustas**: una barra lateral que desaparece un instante ya no te deja atrapado en un panel flotante con un botón que no se puede cerrar, y el panel de carpetas ya no aparece duplicado.
- **El indicador de uso vuelve a actualizarse**: un nuevo tramo de uso añadido por Gemini ya no provoca que se descarte toda la respuesta; el indicador se actualiza desde cualquier conversación y conserva el ámbito multicuenta.
- **Y más**: las exportaciones de informes de Deep Research vuelven al menú, el aislamiento de cuentas en Firefox ya no se atasca, los prompts con barra siguen tu color de acento, el panel de sincronización en la nube muestra una tarjeta de plataforma más clara, y el plugin de la barra de uso de Claude se ha retirado.

<!-- lang:pt -->

> _« Com olhos suficientes, todos os bugs saltam à vista. » — Eric S. Raymond, 《A Catedral e o Bazar》_

### Novidades

- **Insira prompts salvos com \`/\`**: digite \`/\` na caixa do Gemini para buscar seus prompts salvos pelo nome, pré-visualizar um e inseri-lo pelo teclado. Agora ele tem o próprio interruptor, então continua funcionando mesmo se você ocultar a bolha do gerenciador de prompts.
- **Dê nome aos interlocutores nas exportações**: substitua os rótulos padrão Usuário e IA pelos seus próprios nomes. A mudança vale para as exportações em Markdown, PDF e imagem, e fica salva.
- **Use seus prompts como títulos no Markdown** _(desativado por padrão)_: cada turno recebe como título a pergunta que você realmente fez, em vez de um número de turno genérico.
- **Diagnóstico anonimizado em um clique**: o popup pode gerar um relatório de diagnóstico sem conversas, contas ou links — copie em Markdown ou baixe em JSON ao relatar um problema.
- **A largura de leitura agora cobre os artefatos do Claude**: Claude · Largura de leitura confortável passa a valer também nos painéis de artefatos de documento do Claude. Se você já a tinha ativada, toque uma vez em "Conceder acesso ao site necessário" no gerenciador de plugins.
- **O popup lembra onde você estava**: ao reabri-lo, você volta ao mesmo ponto da lista de configurações em vez de pular para o topo.
- **Um instalador de Safari de verdade**: o download para macOS agora abre uma janela de instalação projetada — arraste o Voyager para Aplicativos, com o guia de atualização bem ali.

### Correções

- **Marcadores e estrelas ficam na mensagem certa**: a linha do tempo agora segue os identificadores de mensagem do próprio Gemini, então recarregar uma conversa longa não desloca mais estrelas, carimbos de hora, bifurcações ou destaques — e remover uma estrela não apaga mais o marcador errado.
- **Pasta de backup do Drive renomeada para Voyager Data**: uma pasta existente é renomeada no lugar — nada é movido, copiado ou excluído. O Voyager agora a encontra por um marcador oculto, então você pode renomeá-la ou movê-la para qualquer lugar do Drive sem quebrar a sincronização.
- **Prompts com nomes repetidos sobrevivem à importação e à sincronização**: prompts de mesmo nome não são mais descartados nem sobrescritos ao importar ou sincronizar pelo Drive, e as duplicatas são sinalizadas para você renomeá-las.
- **Nada de prompts em branco pelo atalho de envio**: com «Cmd/Ctrl+Enter para enviar» ativado, pressionar o atalho enquanto um arquivo ainda está sendo enviado não dispara mais um prompt vazio — ele aguarda o upload terminar.
- **Mermaid, em todas as frentes**: exportações em PDF e imagem agora contêm o diagrama renderizado em vez do código-fonte, os diagramas seguem o tema claro ou escuro do Gemini, eles renderizam quando a interface do Gemini está em japonês, coreano, árabe e outros idiomas, e deslizes comuns de sintaxe são corrigidos automaticamente.
- **Remoção de marca d'água mais confiável**: marcas d'água sobre fundos escuros e as difíceis de detectar agora são tratadas, e alternar a configuração passa a valer imediatamente nas abas do Gemini já abertas.
- **Pastas mais robustas**: uma barra lateral que some por um instante não deixa mais você preso em um painel flutuante com um botão que não fecha, e o painel de pastas não aparece mais duplicado.
- **O indicador de uso volta a atualizar**: um novo intervalo de uso adicionado pelo Gemini não faz mais toda a resposta ser descartada; o indicador atualiza a partir de qualquer conversa e mantém o escopo multiconta.
- **E mais**: as exportações de relatório do Deep Research voltaram ao menu, o isolamento de contas no Firefox não trava mais, os prompts com barra seguem sua cor de destaque, o painel de sincronização na nuvem mostra um cartão de plataforma mais claro, e o plugin da barra de uso do Claude foi aposentado.

<!-- lang:ar -->

> _«بما يكفي من العيون، تصبح كل العلل ظاهرة.» — إريك ريموند، 《الكاتدرائية والسوق》_

### الجديد

- **إدراج المطالبات المحفوظة بـ \`/\`**: اكتب \`/\` في مربع كتابة Gemini للبحث في مطالباتك المحفوظة بالاسم، ومعاينة إحداها وإدراجها من لوحة المفاتيح. صار لها الآن مفتاح مستقل، فتظل تعمل حتى لو أخفيت كرة مدير المطالبات.
- **تسمية المتحدثين في عمليات التصدير**: استبدل تسميتَي «المستخدم» و«الذكاء الاصطناعي» الافتراضيتين بأسماء من اختيارك. ينطبق التغيير على التصدير إلى Markdown و PDF والصور، ويُحفَظ اختيارك.
- **استخدام مطالباتك كعناوين في Markdown** _(معطَّل افتراضيًا)_: يصبح عنوان كل دور هو السؤال الذي طرحته فعليًا بدلًا من رقم دور عام.
- **تشخيص مجهول الهوية بنقرة واحدة**: يمكن للنافذة المنبثقة توليد تقرير تشخيصي خالٍ من المحادثات والحسابات والروابط — انسخه بصيغة Markdown أو نزّله بصيغة JSON عند الإبلاغ عن مشكلة.
- **عرض القراءة يشمل الآن مصنوعات Claude**: تمتد إضافة «Claude · عرض قراءة مريح» إلى لوحات مصنوعات المستندات في Claude. إن كنت قد فعّلتها من قبل، فاضغط مرة واحدة على «منح الوصول المطلوب للموقع» في مدير الإضافات.
- **النافذة المنبثقة تتذكر موضعك**: عند إعادة فتحها تعود إلى الموضع نفسه في قائمة الإعدادات بدلًا من القفز إلى الأعلى.
- **مثبِّت لائق لـ Safari**: يفتح تنزيل macOS الآن نافذة تثبيت مصمَّمة — اسحب Voyager إلى «التطبيقات»، ودليل الترقية بجواره مباشرة.

### الإصلاحات

- **الإشارات المرجعية والنجوم تبقى على الرسالة الصحيحة**: صار الخط الزمني يتبع معرّفات الرسائل الخاصة بـ Gemini، فلم تعد إعادة تحميل محادثة طويلة تُزيح النجوم أو الطوابع الزمنية أو التفرعات أو التمييزات — ولم يعد إلغاء النجمة يحذف الإشارة الخاطئة.
- **إعادة تسمية مجلد النسخ الاحتياطي في Drive إلى Voyager Data**: يُعاد تسمية المجلد الموجود في مكانه — دون نقل أي ملف أو نسخه أو حذفه. يعثر Voyager عليه الآن عبر علامة مخفية، فيمكنك إعادة تسميته أو نقله إلى أي مكان في Drive دون تعطيل المزامنة.
- **المطالبات المتشابهة الأسماء تنجو من الاستيراد والمزامنة**: لم تعد المطالبات التي تحمل الاسم نفسه تُحذف أو يُكتب فوقها عند الاستيراد أو المزامنة من Drive، وتُعلَّم النسخ المكررة كي تتمكن من إعادة تسميتها.
- **لا مطالبات فارغة عبر اختصار الإرسال**: عند تفعيل «الإرسال بـ ⌘/Ctrl+Enter»، لم يعد الضغط على الاختصار أثناء رفع ملف يرسل مطالبة فارغة — بل ينتظر اكتمال الرفع.
- **إصلاحات شاملة لـ Mermaid**: صار تصدير PDF والصور يتضمن المخطط بعد رسمه بدلًا من شيفرته المصدرية، وتتبع المخططات سمة Gemini الفاتحة أو الداكنة، وتُرسَم عندما تكون واجهة Gemini باليابانية أو الكورية أو العربية وغيرها، وتُصلَّح أخطاء الصياغة الشائعة تلقائيًا.
- **إزالة أكثر موثوقية للعلامة المائية**: صارت العلامات المائية فوق الخلفيات الداكنة وتلك التي يصعب اكتشافها تُعالَج أيضًا، ويسري تبديل الإعداد فورًا في علامات تبويب Gemini المفتوحة بالفعل.
- **مجلدات أكثر متانة**: لم يعد اختفاء الشريط الجانبي للحظة يتركك عالقًا في لوحة عائمة بزر يتعذر إغلاقه، ولم تعد لوحة المجلدات تظهر مرتين.
- **مؤشر الاستخدام يتحدّث من جديد**: لم يعد نطاق الاستخدام الجديد الذي أضافه Gemini يتسبب في إهمال الاستجابة بأكملها؛ يتحدّث المؤشر من أي محادثة ويحافظ على نطاق الحسابات المتعددة.
- **والمزيد**: عادت خيارات تصدير تقارير Deep Research إلى القائمة، ولم يعد عزل الحسابات في Firefox يتوقف، وتتبع مطالبات الشرطة المائلة لون التمييز لديك، وتعرض لوحة المزامنة السحابية بطاقة منصة أوضح، وأُحيلت إضافة شريط استخدام Claude إلى التقاعد.

<!-- lang:ko -->

> _"보는 눈이 충분히 많으면, 모든 버그는 드러나기 마련이다." — 에릭 레이먼드, 《성당과 시장》_

### 새로운 기능

- **\`/\` 로 저장한 프롬프트 삽입**: Gemini 입력창에 \`/\` 를 입력하면 저장한 프롬프트를 이름으로 검색하고, 미리 본 뒤 키보드만으로 삽입할 수 있습니다. 이제 별도 스위치가 생겨서 프롬프트 관리자 버튼을 숨겨도 계속 사용할 수 있습니다.
- **내보내기에서 화자 이름 지정**: 기본 라벨인 사용자와 AI를 원하는 이름으로 바꿀 수 있습니다. Markdown, PDF, 이미지 내보내기에 모두 적용되며 설정이 기억됩니다.
- **프롬프트를 Markdown 제목으로 사용** _(기본값 꺼짐)_: 각 턴의 제목이 일반적인 턴 번호 대신 실제로 물어본 질문이 됩니다.
- **원클릭 익명화 진단 정보**: 팝업에서 대화, 계정, 링크가 포함되지 않은 진단 리포트를 생성할 수 있습니다. 이슈를 남길 때 Markdown으로 복사하거나 JSON으로 내려받으세요.
- **읽기 너비가 Claude 아티팩트까지 적용**: 「Claude · 편안한 읽기 너비」가 Claude의 문서 아티팩트 패널에도 적용됩니다. 이미 켜 두셨다면 플러그인 관리에서 "필요한 사이트 접근 권한 부여"를 한 번 눌러 주세요.
- **팝업이 보던 위치를 기억**: 팝업을 다시 열면 맨 위로 튀지 않고 설정 목록의 이전 위치로 돌아갑니다.
- **제대로 된 Safari 설치 프로그램**: macOS 다운로드를 열면 디자인된 설치 창이 나타납니다. Voyager를 응용 프로그램으로 끌어다 놓으면 되고, 업그레이드 안내도 바로 옆에 있습니다.

### 수정

- **북마크와 별표가 올바른 메시지에 유지**: 타임라인이 Gemini 자체 메시지 식별자를 따르므로, 긴 대화를 다시 불러와도 별표, 타임스탬프, 분기, 하이라이트가 밀리지 않고, 별표를 해제해도 엉뚱한 북마크가 사라지지 않습니다.
- **Drive 백업 폴더 이름이 Voyager Data로 변경**: 기존 폴더는 그 자리에서 이름만 바뀌며 파일이 이동, 복사, 삭제되지 않습니다. 이제 Voyager가 숨은 표식으로 폴더를 찾으므로 Drive에서 자유롭게 이름을 바꾸거나 옮겨도 동기화가 깨지지 않습니다.
- **이름이 같은 프롬프트가 가져오기와 동기화에서 사라지지 않음**: Drive에서 가져오거나 동기화할 때 같은 이름의 프롬프트가 더 이상 삭제되거나 덮어써지지 않으며, 중복 항목은 표시되어 이름을 바꿀 수 있습니다.
- **전송 단축키로 빈 프롬프트가 나가지 않음**: 「⌘/Ctrl+Enter로 전송」을 켠 상태에서 파일이 아직 업로드 중일 때 단축키를 눌러도 빈 프롬프트가 전송되지 않고 업로드가 끝날 때까지 기다립니다.
- **Mermaid 전반 수정**: PDF와 이미지 내보내기에 소스 대신 렌더링된 다이어그램이 담기고, 다이어그램이 Gemini의 밝은/어두운 테마를 따르며, Gemini 인터페이스가 일본어, 한국어, 아랍어 등일 때도 렌더링되고, 흔한 문법 실수는 자동으로 교정됩니다.
- **더 안정적인 워터마크 제거**: 어두운 배경 위의 워터마크와 감지하기 어려운 워터마크도 처리되며, 설정을 바꾸면 이미 열려 있는 Gemini 탭에 즉시 반영됩니다.
- **더 튼튼한 폴더**: 사이드바가 잠깐 사라져도 닫을 수 없는 버튼이 남은 플로팅 패널에 갇히지 않고, 폴더 패널이 두 개로 보이지도 않습니다.
- **사용량 표시가 다시 갱신**: Gemini가 추가한 새 사용량 구간 때문에 응답 전체가 버려지는 일이 없어졌고, 어떤 대화에서든 갱신되며 다중 계정 범위도 유지됩니다.
- **그 외**: Deep Research 리포트 메뉴에 내보내기 항목이 돌아왔고, Firefox의 계정 격리가 멈추지 않으며, 슬래시 프롬프트가 강조 색상을 따르고, 클라우드 동기화 패널이 더 명확한 플랫폼 카드로 바뀌었으며, Claude 사용량 바 플러그인은 종료되었습니다.

<!-- lang:ru -->

> _«При достаточном количестве глаз все ошибки лежат на поверхности.» — Эрик Реймонд, 《Собор и базар》_

### Новое

- **Вставка сохранённых промптов через \`/\`**: введите \`/\` в поле ввода Gemini, чтобы найти сохранённые промпты по имени, посмотреть предпросмотр и вставить нужный с клавиатуры. Теперь у функции есть отдельный переключатель, поэтому она работает даже при скрытом шарике менеджера промптов.
- **Имена собеседников в экспорте**: замените стандартные подписи «Пользователь» и «ИИ» своими. Изменение применяется к экспорту в Markdown, PDF и изображение и запоминается.
- **Ваши промпты как заголовки Markdown** _(по умолчанию выключено)_: заголовком каждого хода становится заданный вами вопрос, а не общий номер хода.
- **Обезличенная диагностика в один клик**: во всплывающем окне можно собрать диагностический отчёт без бесед, аккаунтов и ссылок — скопируйте его в Markdown или скачайте в JSON при создании issue.
- **Ширина чтения теперь охватывает артефакты Claude**: «Claude · Комфортная ширина чтения» распространяется и на панели документных артефактов Claude. Если вы уже включали её, нажмите один раз «Предоставить необходимый доступ к сайту» в менеджере плагинов.
- **Всплывающее окно помнит, где вы были**: при повторном открытии вы возвращаетесь к тому же месту в списке настроек, а не к началу.
- **Нормальный установщик для Safari**: загрузка для macOS теперь открывает оформленное окно установки — перетащите Voyager в «Программы», руководство по обновлению рядом.

### Исправления

- **Закладки и звёзды остаются на нужном сообщении**: таймлайн теперь опирается на собственные идентификаторы сообщений Gemini, поэтому перезагрузка длинной беседы больше не сдвигает звёзды, метки времени, форки и подсветку, а снятие звезды не удаляет чужую закладку.
- **Папка резервных копий в Drive переименована в Voyager Data**: существующая папка переименовывается на месте — ничего не перемещается, не копируется и не удаляется. Voyager теперь находит её по скрытой метке, так что вы можете переименовать или перенести её куда угодно в Drive, не сломав синхронизацию.
- **Промпты с одинаковыми именами переживают импорт и синхронизацию**: одноимённые промпты больше не отбрасываются и не перезаписываются при импорте или синхронизации из Drive, а дубликаты помечаются, чтобы вы могли их переименовать.
- **Никаких пустых промптов из-за горячей клавиши отправки**: при включённой отправке по Cmd/Ctrl+Enter нажатие сочетания во время загрузки файла больше не отправляет пустой промпт — оно дожидается завершения загрузки.
- **Mermaid по всем фронтам**: экспорт в PDF и изображение теперь содержит отрисованную диаграмму вместо её исходного кода, диаграммы следуют светлой или тёмной теме Gemini, они отрисовываются, когда интерфейс Gemini на японском, корейском, арабском и других языках, а типичные огрехи синтаксиса исправляются автоматически.
- **Более надёжное удаление водяных знаков**: теперь обрабатываются водяные знаки на тёмном фоне и трудно определяемые, а переключение настройки сразу срабатывает в уже открытых вкладках Gemini.
- **Более устойчивые папки**: ненадолго пропавшая боковая панель больше не оставляет вас в плавающей панели с кнопкой, которую нельзя закрыть, а панель папок не появляется дважды.
- **Индикатор использования снова обновляется**: новый сегмент использования от Gemini больше не приводит к отбрасыванию всего ответа; индикатор обновляется из любой беседы и сохраняет область нескольких аккаунтов.
- **И ещё**: экспорт отчётов Deep Research вернулся в меню, изоляция аккаунтов в Firefox больше не зависает, слэш-промпты следуют вашему акцентному цвету, панель облачной синхронизации показывает более понятную карточку платформы, а плагин полосы использования Claude выведен из обращения.
`;export{e as default};
