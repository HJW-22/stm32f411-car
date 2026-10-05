const e=`<!-- lang:en -->

> _"Into the Unknown" — DeepSeek_

### Highlights

- 🐳 **DeepSeek support**: five official plugins — a timeline with starred messages and search, formula copy, an adjustable reading width, Vim editing in the composer, and code that keeps its own lines.

### New

- **Reorder saved prompts**: drag by the handle at the end of a row, or use ↑/↓. The order stays right while a search or filter hides part of the list.
- **Pin prompts**: the star at the end of a row keeps the ones you use above the rest.
- **New plugins show up on their own**: a new plugin or a fix no longer waits for an extension release.

### Fixes

- **Template variables in any script**: \`{{主题}}\`, \`{{테마}}\` and \`{{тема}}\` were not read as templates — the fill surface stayed shut and the raw text went to the model. Eight of the ten languages were affected; all ten work now.
- **Template Copy and Insert**: changing the preference in the popup while a fill surface is open no longer changes what its button does.
- **Timeline order**: scrolling up in a long :claude: Claude conversation no longer files its opening turns behind the rest, and compact ticks no longer cluster into a barcode.
- **:chatgpt: ChatGPT export**: a blank turn no longer fails the whole export.
- **Folder multi-select**: the remove confirmation, the selection count and the exit button are no longer hardcoded English.
- **:gemini: Gemini chat width**: the slider used to widen only your own messages while Gemini's answers stayed put. Answers, code blocks and the action row now follow it.
- **Timeline jumps**: a jump across a long conversation glides instead of teleporting. It still lands instantly with reduced motion on.
- **Starred markers**: switching conversations no longer paints the previous one's markers over the new one.
- **Default model**: :gemini: Gemini writes "Flash" on the button and "3.8 Flash" in the picker, so every new chat had to open the picker to confirm your default. Not any more — and a model rename follows.
- **Firefox**: some styles failed silently on older Firefox; they now degrade properly.

<!-- lang:zh -->

> _「探索未至之境」——DeepSeek_

### 亮点

- 🐳 **DeepSeek 支持**：五个官方插件——带收藏和搜索的时间线、公式复制、可调节的阅读宽度、输入框里的 Vim 编辑，以及代码不折行。

### 新增

- **提示词排序**：拖行尾的手柄排序，也可以用 ↑/↓。搜索或筛选时顺序依然是对的。
- **置顶提示词**：点行尾的星标，把常用的固定在最上面。
- **新插件会自己出现**：新插件和修复不用再等扩展发版本。

### 修复

- **模板变量支持任何文字**：\`{{主题}}\`、\`{{테마}}\`、\`{{тема}}\` 以前不算模板，填空界面不打开，原样发给了模型。十种语言里八种中招，现在都好了。
- **模板的复制和插入**：填空界面开着时去弹窗改偏好，不会再改掉这个界面上按钮的行为。
- **时间线顺序**：:claude: Claude 的长对话里往上翻，开头几轮不会再被排到后面。紧凑模式的刻度也不再挤成一条形码。
- **:chatgpt: ChatGPT 导出**：空白轮次不会再让整次导出失败。
- **文件夹多选**：移出确认、已选数量和退出按钮不再是写死的英文。
- **:gemini: Gemini 的对话宽度**：滑块以前只推宽你自己的消息，Gemini 的回答纹丝不动。现在回答、代码块和操作行都跟着变宽。
- **时间线跳转**：跨很远的跳转是滑过去的，不再瞬移。开了「减少动态效果」仍然直接落位。
- **收藏标记**：切换对话后，上一段对话的收藏标记不会再盖到新对话上。
- **默认模型**：:gemini: Gemini 按钮上写「Flash」、选择器里写「3.8 Flash」，对不上，所以每开一个新对话都得打开选择器确认。现在不用了，模型改名也跟得上。
- **Firefox**：旧版本 Firefox 上有些样式会无声失效，现在会正常降级。

<!-- lang:zh_TW -->

> _「探索未至之境」——DeepSeek_

### 亮點

- 🐳 **DeepSeek 支援**：五個官方外掛——附收藏與搜尋的時間軸、公式複製、可調整的閱讀寬度、輸入框裡的 Vim 編輯，以及程式碼不折行。

### 新增

- **提示詞排序**：拖列尾的握把排序，也可以用 ↑/↓。搜尋或篩選時順序依然正確。
- **置頂提示詞**：點列尾的星號，把常用的固定在最上面。
- **新外掛會自己出現**：新外掛和修正不用再等擴充功能發版本。

### 修復

- **模板變數支援任何文字**：\`{{主題}}\`、\`{{테마}}\`、\`{{тема}}\` 以前不算模板，填空介面不會開啟，原樣送給了模型。十種語言裡八種中招，現在都好了。
- **模板的複製與插入**：填空介面開著時去彈出視窗改偏好，不會再改掉這個介面上按鈕的行為。
- **時間軸順序**：:claude: Claude 的長對話裡往上捲，開頭幾輪不會再被排到後面。精簡模式的刻度也不再擠成一條碼。
- **:chatgpt: ChatGPT 匯出**：空白輪次不會再讓整次匯出失敗。
- **資料夾多選**：移出確認、已選數量和離開按鈕不再是寫死的英文。
- **:gemini: Gemini 的對話寬度**：滑桿以前只推寬你自己的訊息，Gemini 的回覆紋絲不動。現在回覆、程式碼區塊和操作列都跟著變寬。
- **時間軸跳轉**：跨很遠的跳轉是滑過去的，不再瞬移。開了「減少動態效果」仍然直接落位。
- **收藏標記**：切換對話後，上一段對話的收藏標記不會再蓋到新對話上。
- **預設模型**：:gemini: Gemini 按鈕上寫「Flash」、選擇器裡寫「3.8 Flash」，對不上，所以每開一個新對話都得打開選擇器確認。現在不用了，模型改名也跟得上。
- **Firefox**：舊版本 Firefox 上有些樣式會無聲失效，現在會正常降級。

<!-- lang:ja -->

> _「未知の領域へ」— DeepSeek_

### ハイライト

- 🐳 **DeepSeek 対応**：公式プラグインを 5 つ——スター付きメッセージと検索を備えたタイムライン、数式コピー、調整できる本文幅、入力欄の Vim 編集、コードが折り返されないことです。

### 新機能

- **保存したプロンプトの並べ替え**：行末のハンドルをドラッグするか、↑/↓ で移動できます。検索や絞り込みで一部が隠れていても順序は正しいままです。
- **プロンプトのピン留め**：行末の星で、よく使うものを一番上に固定できます。
- **新しいプラグインはひとりでに現れます**：新しいプラグインや修正が拡張機能のリリースを待たなくなりました。

### 修正

- **どの文字でも書けるテンプレート変数**：\`{{主題}}\`・\`{{테마}}\`・\`{{тема}}\` はテンプレートと認識されず、入力画面が開かないまま model へそのまま送られていました。10 言語中 8 言語が該当し、今はすべて使えます。
- **テンプレートのコピーと挿入**：入力画面を開いたままポップアップで設定を変えても、その画面のボタンの動作は変わりません。
- **タイムラインの順序**：:claude: Claude の長い会話で上にスクロールしても冒頭のターンが後ろに回らず、コンパクト表示の目盛りもバーコードのように固まりません。
- **:chatgpt: ChatGPT のエクスポート**：空のターンでエクスポート全体が失敗しなくなりました。
- **フォルダの複数選択**：削除の確認、選択数、終了ボタンが英語の直書きではなくなりました。
- **:gemini: Gemini の会話幅**：スライダーは自分の発言しか広げられず、Gemini の回答は動きませんでした。今は回答もコードブロックも操作行も一緒に広がります。
- **タイムラインのジャンプ**：長い会話を大きく飛ぶときも滑らかに移動します。視差効果を減らす設定なら従来どおり即座に着地します。
- **スターの印**：会話を切り替えても、前の会話の印が新しい会話に残りません。
- **既定のモデル**：:gemini: Gemini はボタンに「Flash」、ピッカーに「3.8 Flash」と書くため、新しいチャットのたびにピッカーを開いて確認する必要がありました。もう不要で、モデル名の変更にも追随します。
- **Firefox**：古い Firefox で一部のスタイルが黙って効かなくなっていたのを、正しく劣化するようにしました。

<!-- lang:fr -->

> _« Vers l'inconnu » — DeepSeek_

### Points forts

- 🐳 **Prise en charge de DeepSeek** : cinq plugins officiels — une chronologie avec messages favoris et recherche, la copie de formules, une largeur de lecture réglable, l'édition Vim dans le champ de saisie, et du code qui garde ses propres lignes.

### Nouveautés

- **Réordonner les prompts enregistrés** : faites glisser par la poignée en fin de ligne, ou utilisez ↑/↓. L'ordre reste juste même quand une recherche masque une partie de la liste.
- **Épingler des prompts** : l'étoile en fin de ligne garde vos favoris au-dessus des autres.
- **Les nouveaux plugins apparaissent tout seuls** : un nouveau plugin ou un correctif n'attend plus une publication de l'extension.

### Corrections

- **Variables de modèle dans n'importe quelle écriture** : \`{{主题}}\`, \`{{테마}}\` et \`{{тема}}\` n'étaient pas reconnus comme modèles — le formulaire ne s'ouvrait pas et le texte brut partait au modèle. Huit des dix langues étaient touchées ; les dix fonctionnent.
- **Copier et Insérer d'un modèle** : changer la préférence dans la popup pendant qu'un formulaire est ouvert ne change plus ce que fait son bouton.
- **Ordre de la chronologie** : remonter dans une longue conversation :claude: Claude ne relègue plus les premiers tours, et les repères compacts ne s'agglutinent plus en code-barres.
- **:chatgpt: Export ChatGPT** : un tour vide ne fait plus échouer tout l'export.
- **Sélection multiple dans les dossiers** : la confirmation, le compteur et le bouton de sortie ne sont plus en anglais codé en dur.
- **:gemini: Largeur de conversation Gemini** : le curseur n'élargissait que vos messages, les réponses restaient figées. Réponses, blocs de code et barre d'actions suivent maintenant.
- **Sauts de la chronologie** : un saut à travers une longue conversation glisse au lieu de se téléporter. Il reste instantané avec les animations réduites.
- **Repères favoris** : changer de conversation n'affiche plus les repères de la précédente.
- **Modèle par défaut** : :gemini: Gemini écrit « Flash » sur le bouton et « 3.8 Flash » dans le sélecteur, il fallait donc ouvrir le sélecteur à chaque nouvelle discussion. Plus maintenant — et un renommage est suivi.
- **Firefox** : certains styles échouaient en silence sur les anciennes versions ; ils se dégradent correctement.

<!-- lang:es -->

> _«Hacia lo desconocido» — DeepSeek_

### Destacados

- 🐳 **Compatibilidad con DeepSeek**: cinco plugins oficiales — una línea de tiempo con mensajes destacados y búsqueda, copia de fórmulas, un ancho de lectura ajustable, edición Vim en el campo de escritura, y código que conserva sus propias líneas.

### Novedades

- **Reordenar los prompts guardados**: arrastra por el asa al final de la fila, o usa ↑/↓. El orden sigue bien aunque una búsqueda oculte parte de la lista.
- **Fijar prompts**: la estrella al final de la fila mantiene arriba los que más usas.
- **Los plugins nuevos aparecen solos**: un plugin nuevo o una corrección ya no esperan a una publicación de la extensión.

### Correcciones

- **Variables de plantilla en cualquier escritura**: \`{{主题}}\`, \`{{테마}}\` y \`{{тема}}\` no se reconocían como plantillas: el formulario no se abría y el texto en bruto llegaba al modelo. Ocho de los diez idiomas estaban afectados; ahora funcionan los diez.
- **Copiar e Insertar de una plantilla**: cambiar la preferencia en la ventana emergente con un formulario abierto ya no cambia lo que hace su botón.
- **Orden de la línea de tiempo**: subir en una conversación larga de :claude: Claude ya no manda atrás los primeros turnos, y las marcas compactas ya no se amontonan.
- **:chatgpt: Exportación de ChatGPT**: un turno en blanco ya no hace fallar toda la exportación.
- **Selección múltiple en carpetas**: la confirmación, el recuento y el botón de salir ya no están en inglés fijo.
- **:gemini: Ancho de conversación en Gemini**: el deslizador solo ensanchaba tus mensajes y las respuestas no se movían. Ahora respuestas, bloques de código y fila de acciones lo siguen.
- **Saltos de la línea de tiempo**: un salto largo se desliza en vez de teletransportarse. Sigue siendo instantáneo con menos animación.
- **Marcas de favoritos**: cambiar de conversación ya no pinta las marcas de la anterior.
- **Modelo por defecto**: :gemini: Gemini escribe «Flash» en el botón y «3.8 Flash» en el selector, así que cada chat nuevo obligaba a abrir el selector. Ya no — y sigue un cambio de nombre.
- **Firefox**: algunos estilos fallaban en silencio en versiones antiguas; ahora se degradan bien.

<!-- lang:pt -->

> _«Rumo ao desconhecido» — DeepSeek_

### Destaques

- 🐳 **Suporte ao DeepSeek**: cinco plugins oficiais — uma linha do tempo com mensagens favoritas e busca, cópia de fórmulas, uma largura de leitura ajustável, edição Vim no campo de escrita, e código que mantém as suas próprias linhas.

### Novidades

- **Reordenar os prompts salvos**: arraste pela alça no fim da linha, ou use ↑/↓. A ordem continua certa mesmo com uma busca escondendo parte da lista.
- **Fixar prompts**: a estrela no fim da linha mantém os mais usados acima dos demais.
- **Os plugins novos aparecem sozinhos**: um plugin novo ou uma correção não espera mais por uma publicação da extensão.

### Correções

- **Variáveis de modelo em qualquer escrita**: \`{{主题}}\`, \`{{테마}}\` e \`{{тема}}\` não eram reconhecidos como modelos — o formulário não abria e o texto cru ia para o modelo. Oito dos dez idiomas eram afetados; os dez funcionam agora.
- **Copiar e Inserir de um modelo**: mudar a preferência no popup com um formulário aberto não muda mais o que o botão dele faz.
- **Ordem da linha do tempo**: rolar para cima numa conversa longa do :claude: Claude não joga mais os primeiros turnos para trás, e as marcas compactas não se amontoam.
- **:chatgpt: Exportação do ChatGPT**: um turno em branco não derruba mais a exportação inteira.
- **Seleção múltipla em pastas**: a confirmação, a contagem e o botão de sair não estão mais em inglês fixo.
- **:gemini: Largura da conversa no Gemini**: o controle alargava só as suas mensagens e as respostas ficavam paradas. Agora respostas, blocos de código e linha de ações acompanham.
- **Saltos da linha do tempo**: um salto longo desliza em vez de teletransportar. Continua instantâneo com animações reduzidas.
- **Marcas de favoritos**: trocar de conversa não pinta mais as marcas da anterior.
- **Modelo padrão**: :gemini: o Gemini escreve «Flash» no botão e «3.8 Flash» no seletor, então cada conversa nova exigia abrir o seletor. Não mais — e acompanha uma renomeação.
- **Firefox**: alguns estilos falhavam em silêncio em versões antigas; agora degradam direito.

<!-- lang:ar -->

> _«نحو المجهول» — DeepSeek_

### أبرز التحديثات

- 🐳 **دعم DeepSeek**: خمس إضافات رسمية — خط زمني مع الرسائل المميّزة والبحث، ونسخ الصيغ، وعرض قراءة قابل للضبط، وتحرير Vim في حقل الإدخال، وشيفرة تحتفظ بأسطرها كما هي.

### الجديد

- **إعادة ترتيب المطالبات المحفوظة**: اسحب من المقبض في نهاية الصف، أو استخدم ↑/↓. يبقى الترتيب صحيحًا حتى لو أخفى بحثٌ جزءًا من القائمة.
- **تثبيت المطالبات**: النجمة في نهاية الصف تُبقي ما تستخدمه كثيرًا في الأعلى.
- **الإضافات الجديدة تظهر من تلقاء نفسها**: لم تعد إضافة جديدة أو إصلاح ينتظر إصدارًا للامتداد.

### الإصلاحات

- **متغيّرات القوالب بأي كتابة**: لم تكن \`{{主题}}\` و\`{{테마}}\` و\`{{тема}}\` تُقرأ كقوالب — لا تُفتح واجهة التعبئة ويذهب النص الخام إلى النموذج. ثماني لغات من العشر كانت متأثرة، والعشر تعمل الآن.
- **نسخ وإدراج القالب**: تغيير التفضيل في النافذة المنبثقة وواجهة التعبئة مفتوحة لم يعد يغيّر ما يفعله زرّها.
- **ترتيب الخط الزمني**: التمرير لأعلى في محادثة :claude: Claude طويلة لم يعد يؤخّر أدوارها الأولى، ولم تعد العلامات المضغوطة تتكدّس.
- **:chatgpt: تصدير ChatGPT**: لم يعد دور فارغ يُفشل التصدير كله.
- **التحديد المتعدد للمجلدات**: لم تعد رسالة التأكيد والعدّاد وزر الخروج إنجليزية مكتوبة يدويًا.
- **:gemini: عرض المحادثة في Gemini**: كان الشريط يوسّع رسائلك وحدها بينما تبقى الردود ثابتة. صارت الردود وكتل الشيفرة وصف الإجراءات تتبعه.
- **قفزات الخط الزمني**: القفزة الطويلة تنزلق بدل أن تنتقل فجأة. وتبقى فورية مع تقليل الحركة.
- **علامات المفضّلة**: تبديل المحادثة لم يعد يرسم علامات السابقة.
- **النموذج الافتراضي**: :gemini: يكتب Gemini «Flash» على الزر و«3.8 Flash» في المنتقي، فكانت كل محادثة جديدة تُلزمك بفتح المنتقي. لم يعد كذلك، ويتابع تغيير الاسم.
- **Firefox**: كانت بعض الأنماط تفشل بصمت على الإصدارات القديمة، وصارت تتراجع كما ينبغي.

<!-- lang:ko -->

> _"미지의 영역으로" — DeepSeek_

### 주요 변경사항

- 🐳 **DeepSeek 지원**: 공식 플러그인 다섯 가지 — 즐겨찾기 메시지와 검색을 갖춘 타임라인, 수식 복사, 조절 가능한 읽기 너비, 입력창의 Vim 편집, 코드가 줄바꿈되지 않는 것입니다.

### 새 기능

- **저장한 프롬프트 순서 바꾸기**: 행 끝의 손잡이를 끌거나 ↑/↓ 로 옮깁니다. 검색이나 필터가 일부를 가려도 순서는 그대로입니다.
- **프롬프트 고정**: 행 끝의 별표로 자주 쓰는 것을 맨 위에 둡니다.
- **새 플러그인은 알아서 나타납니다**: 새 플러그인이나 수정이 확장 프로그램 배포를 기다리지 않습니다.

### 수정

- **어떤 문자로든 쓰는 템플릿 변수**: \`{{主题}}\`, \`{{테마}}\`, \`{{тема}}\` 는 템플릿으로 읽히지 않아 입력 화면이 열리지 않고 원문이 그대로 전달됐습니다. 10 개 언어 중 8 개가 해당됐고, 이제 모두 됩니다.
- **템플릿의 복사와 삽입**: 입력 화면이 열린 채 팝업에서 설정을 바꿔도 그 화면 버튼의 동작은 그대로입니다.
- **타임라인 순서**: :claude: Claude 의 긴 대화에서 위로 스크롤해도 첫 턴들이 뒤로 밀리지 않고, 축소 모드 눈금도 뭉치지 않습니다.
- **:chatgpt: ChatGPT 내보내기**: 빈 턴 하나가 내보내기 전체를 실패시키지 않습니다.
- **폴더 다중 선택**: 제거 확인, 선택 개수, 나가기 버튼이 더 이상 영어로 박혀 있지 않습니다.
- **:gemini: Gemini 의 대화 너비**: 슬라이더가 내 메시지만 넓히고 답변은 그대로였습니다. 이제 답변과 코드 블록, 동작 줄도 따라갑니다.
- **타임라인 이동**: 먼 거리 이동이 순간이동 대신 미끄러집니다. 동작 줄이기를 켰다면 예전처럼 바로 도착합니다.
- **즐겨찾기 표시**: 대화를 바꿔도 이전 대화의 표시가 남지 않습니다.
- **기본 모델**: :gemini: Gemini 는 버튼에 「Flash」, 선택기에 「3.8 Flash」 라고 써서 새 대화마다 선택기를 열어 확인해야 했습니다. 이제 아니고, 이름이 바뀌어도 따라갑니다.
- **Firefox**: 낮은 버전 Firefox 에서 일부 스타일이 조용히 실패하던 것을 제대로 낮추도록 했습니다.

<!-- lang:ru -->

> _«Навстречу неизведанному» — DeepSeek_

### Основные изменения

- 🐳 **Поддержка DeepSeek**: пять официальных плагинов — таймлайн с избранными сообщениями и поиском, копирование формул, настраиваемая ширина чтения, редактирование в стиле Vim в поле ввода и код, который не переносится.

### Новое

- **Порядок сохранённых промптов**: перетащите за рукоятку в конце строки или используйте ↑/↓. Порядок остаётся верным, даже когда поиск скрывает часть списка.
- **Закрепление промптов**: звёздочка в конце строки держит нужные выше остальных.
- **Новые плагины появляются сами**: новый плагин или исправление больше не ждут выпуска расширения.

### Исправления

- **Переменные шаблона в любой письменности**: \`{{主题}}\`, \`{{테마}}\` и \`{{тема}}\` не читались как шаблоны — окно заполнения не открывалось, и в модель уходил сырой текст. Затронуто было восемь языков из десяти, теперь работают все.
- **Копировать и Вставить у шаблона**: изменение настройки во всплывающем окне при открытом окне заполнения больше не меняет действие его кнопки.
- **Порядок таймлайна**: прокрутка вверх в длинной беседе :claude: Claude больше не отправляет первые реплики в конец, а компактные засечки не сбиваются в штрихкод.
- **:chatgpt: Экспорт ChatGPT**: пустая реплика больше не срывает весь экспорт.
- **Множественный выбор в папках**: подтверждение, счётчик и кнопка выхода больше не зашиты по-английски.
- **:gemini: Ширина беседы в Gemini**: ползунок расширял только ваши сообщения, а ответы стояли на месте. Теперь за ним следуют ответы, блоки кода и строка действий.
- **Переходы по таймлайну**: длинный переход скользит, а не телепортирует. При уменьшенной анимации он по-прежнему мгновенный.
- **Отметки избранного**: переключение беседы больше не рисует отметки предыдущей.
- **Модель по умолчанию**: :gemini: Gemini пишет «Flash» на кнопке и «3.8 Flash» в списке, поэтому каждый новый чат приходилось открывать список. Больше нет — и переименование отслеживается.
- **Firefox**: часть стилей молча не работала на старых версиях; теперь они деградируют как надо.
`;export{e as default};
