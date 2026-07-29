# Незалежне дослідження: .NET GC, Go GC і чесність порівняння

## Звідки взялася ідея

Мені трапилася на очі стаття Андрія Курдюмова, aka
[@kant2002](https://github.com/kant2002),
[«Integrating .NET GC in your C++ application»](https://kant2002.github.io/en/dotnet/open-source/2026/07/12/dotnet-gc.html).
Він видер GC із .NET Runtime, створив усю необхідну обв'язку execution engine і
запустив колектор як частину звичайної C++ програми.

Сам по собі цей трюк уже цікавий, але його реальна мета була іншою: отримати
майданчик, де можна порівнювати різні GC — алгоритм з алгоритмом — максимально
відв'язавши їх від решти мовного runtime. Особливо цікавив Go — через помітно
інший дизайн GC і, чого вже приховувати, через певну пиху представників цієї
меншини.

Тому до початкового прикладу я додав експериментальний порт Go 1.22.2 GC,
спільний набір тестів, нативні Go та .NET як контрольні варіанти, а також виклик
Go runtime з C++ через `c-shared`. Це не офіційне продовження статті Андрія, а
окреме дослідження, яке виросло з його роботи.

## Що довелося винести з runtime

У випадку .NET GC уже існує як відносно відокремлений компонент, але сам по собі
він однаково не запускається. Йому потрібен мінімальний execution engine:
`GCToEEInterface`, облік managed threads, allocation contexts, точні roots,
write barrier, зупинка й відновлення mutator-ів, safepoints і підтримка
background GC. Саме цю обв'язку створив Андрій; у моїх тестах вона стала одним
із двох standalone-host-ів.

З Go так зробити значно важче. Його GC не є бібліотекою, яку можна вирізати з
`runtime/mgc.go` і під'єднати до C++. Разом із колектором довелося відтворити:

- span allocator із 8 KiB pages, size classes, allocation/mark bitmaps,
  per-mutator fast path і повторним використанням slots;
- точні type descriptors і зареєстровані roots замість metadata, stack maps і
  global maps, які у звичайному Go генерує compiler;
- concurrent marking, work queues, hybrid Yuasa/Dijkstra write barrier,
  allocation assists, sweeping і pacer;
- P-подібні mutator leases, cooperative safepoints та worker pool замість
  справжньої зв'язки goroutines, M і P у Go scheduler;
- weak handles, finalization contract, memory limit і повернення сторінок
  операційній системі, потрібні для спільних тестів.

---
У справжньому Go є модель G–M–P:

- G — goroutine;
- M — OS thread;
- P — логічний ресурс, який дає потоку право виконувати Go-код і містить локальні allocator/GC caches.
----

Порт прив'язаний до Go 1.22.2 і залишається експериментальним. У ньому немає
compiler stack maps, scheduler preemption, повного per-P CPU accounting,
production scavenger policy та кількох інших fast paths справжнього runtime.
Тому він придатний для перевірки алгоритму й контракту, але його не можна
видавати за «продуктивність Go».

Окремо я перевірив практичний обхідний шлях: Go можна зібрати як `c-shared`
library і викликати з C++. У такому варіанті об'єкти залишаються в Go heap, а
C++ тримає лише generation-checked integer handles. Нативний Go GC справді
збирає цю пам'ять, однак дрібнозернистий API платить за C ABI transition на
кожній операції. Для реального застосунку межа має бути грубшою: batch або
ціла domain operation за один виклик.

## Чим відрізняються .NET GC і Go GC

### .NET GC

- **Generational.** Більшість нових об'єктів потрапляє в Gen0, тому масу
  короткоживучого сміття можна прибрати без сканування всього heap.
- **Moving і compacting.** Звичайні managed objects можуть переміщуватися, а
  вільний простір — ущільнюватися. За це host платить точними roots, handles і
  write barrier; pinning, LOH та POH мають окремі обмеження.
- **Оптимізований для throughput.** Server GC використовує кілька heap-ів і
  allocation contexts, але потребує складнішого контракту з execution engine.
- **Багатший runtime contract.** Weak references, finalization, object
  relocation і pinning доступні через штатні механізми GC.
- **Уникнення heap.** Розробник насамперед використовує `struct`, `Span<T>` і
  `stackalloc`. Додатково .NET 9/10 JIT може через escape analysis прибирати
  деякі boxing, delegate, enumerator, object та array allocations. Це залежить
  від inlining, tiered compilation і dynamic PGO.

### Go GC

- **Non-generational mark-and-sweep.** Кожен цикл розглядає весь live heap, тому
  allocation rate і розмір живого графа важливіші, ніж вартість окремої Gen0
  collection у .NET.
- **Concurrent, але non-moving.** Hybrid Yuasa/Dijkstra barrier дозволяє
  виконувати marking паралельно з програмою, проте живі heap-об'єкти не
  переселяються для compaction.
- **Інша allocator architecture.** Size classes, spans, per-P caches,
  allocation assists і pacer тісно інтегровані з Go scheduler.
- **Простіші адреси, слабша compaction.** Стабільні адреси полегшують частину
  runtime contract, але частково зайняті spans неможливо ущільнити перенесенням
  survivors.
- **Escape analysis є системно важливою.** Під час `go build` компілятор залишає
  значення на goroutine stack, якщо доводить, що воно не переживе frame; інакше
  переносить його в GC heap. Escape summaries працюють і через межі пакетів.
  Для non-generational GC успішний аналіз повністю прибирає відповідну роботу зі
  scanning та pacing, а не лише здешевлює allocation. .NET став розвивати цю частину активно лише з нещодавно (.NET10-11)

Go не виконує класичну дефрагментацію heap: живі об'єкти не переміщуються, щоб
закрити проміжки між ними. Водночас allocator повторно використовує вільні
slots, порожні spans повертаються allocator-у, а scavenger може повернути вільні
фізичні сторінки операційній системі. Точне формулювання таке: **Go GC є
non-moving і non-compacting, але повторно використовує spans та scavenges
вільні сторінки**. .NET може compact-ити звичайний managed heap, хоча pinning
заважає переміщенню, а LOH і POH мають окремі правила.

Це також показує межу самого порівняння. Наш C++ benchmark навмисно викликає
`Allocate` на кожній ітерації, тому обходить escape analysis обох компіляторів.
Він вимірює вартість алокацій, які вже потрапили в managed heap, але не
здатність мови їх уникати. У реальному Go частина значень залишиться на
goroutine stack; у .NET аналогічний ефект можуть дати value types, `stackalloc`
та JIT. Рішення Go compiler можна побачити через
`go build -gcflags='all=-m=2' ./...`.

## Чому з'явилося порівняння в рідних runtime

Спочатку хотілося відокремити алгоритм GC від усього зайвого. Але після
портованого Go стало очевидно, що «зайве» — allocation fast paths, compiler
stack maps, safepoints, scheduler, escape analysis і representation roots —
суттєво визначає результат.

Тому до двох standalone-варіантів я додав чотири контрольні:

- **Native Go** — той самий логічний workload, скомпільований справжнім Go
  compiler і виконаний у Go runtime.
- **Go `c-shared`** — нативний Go heap і GC, але керування workload-ом із C++
  через три C ABI calls на ітерацію.
- **.NET 11 JIT/PGO** — Release, Tiered JIT, Dynamic PGO та вимкнений
  ReadyToRun, щоб після warmup код дійшов до оптимізованого Tier1.
- **.NET 11 NativeAOT** — self-contained build з
  `OptimizationPreference=Speed`.

Ці колонки вже не є чистим «алгоритм проти алгоритму». Саме тому вони й
потрібні: standalone показує ціну колектора в однаковому host contract, а
native — результат усієї зв'язки **мова + compiler + runtime + GC**.

## Методика

Standalone-колектори отримують однаковий потік операцій над 24-байтовим вузлом
із двома pointer-полями. Native-реалізації відтворюють той самий логічний граф
і порядок операцій засобами своєї мови.

Перед кожним вимірюванням реалізація виконує **100 000 warmup-операцій того
самого сценарію на окремому state**. У timed region цей state не потрапляє.
Кожну комбінацію запускали сім разів у свіжому процесі, порядок реалізацій
ротувався. Для кожного рядка median wall time найшвидшої реалізації
нормалізовано до `1.00`; решта значень показують, у скільки разів відповідний
варіант повільніший.

Performance suite містить вісім профілів навантаження:

- малий і великий стабільний live set;
- довгоживучий ланцюжок із короткоживучим сміттям;
- dead bursts по 4096 об'єктів і immediate-death варіант, де root звільняється
  відразу;
- bursts із 24-байтових pointer-free об'єктів, які не потребують scanning
  pointer payload;
- безперервне нарощування живого графа;
- pointer churn, який ізолює ціну stores і write barrier.

Перед performance runs спільний correctness suite перевіряє цикли, глибокі й
широкі графи, weak handles, finalization, concurrent marking, pointer churn,
кілька mutator-ів і memory limit. Це важливо: швидкий колектор, який губить
живий об'єкт, не є швидким колектором.

## Результати на нашому хості

Менше — краще. `1.00` і жирний шрифт позначають переможця рядка.

| Сценарій | C++ Go port | .NET 10 standalone | Go `c-shared` | Native Go | .NET 11 JIT/PGO | .NET 11 NativeAOT |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Small live: 1M / 4K roots | 5.91 | 7.64 | 22.53 | 2.88 | 1.15 | **1.00** |
| Large live: 1M / 65K roots | 3.48 | 3.64 | 7.87 | 1.14 | 1.07 | **1.00** |
| Old chain: 1M / 250K live | 65.59 | 11.08 | 31.88 | 6.23 | 2.03 | **1.00** |
| Dead bursts: 1M / batch 4K | 8.40 | 14.70 | 23.69 | 4.30 | 1.39 | **1.00** |
| Immediate death: 1M / batch 1 | 8.05 | 9.79 | 24.67 | 5.48 | 2.11 | **1.00** |
| Pointer-free: 1M / batch 4K | 7.49 | 14.59 | 21.82 | 3.08 | 1.41 | **1.00** |
| Growing chain: 250K live | 23.25 | 3.59 | 8.01 | 1.87 | 1.90 | **1.00** |
| Write churn: 5M / 65K old | 2.68 | 4.78 | 12.59 | 1.22 | **1.00** | 1.13 |

Два нові профілі навмисно перевіряють сильні сторони простішого Go design.
Immediate death мінімізує live set і швидко перевикористовує root slots, а
pointer-free bursts не додають pointer payload до mark work. В обох C++ Go port
випередив standalone .NET — приблизно у 1.22 та 1.95 раза відповідно.
Native-результат інший: повна інтеграція .NET усе одно виявилася швидшою, що
ще раз відділяє властивості алгоритму від якості runtime fast path.

NativeAOT/Speed виграв сім сценаріїв, JIT/PGO — `write churn`. Для цього
single-mutator suite Workstation GC був швидшим у сукупності за Server GC, тому
обидві native .NET колонки використовують його. Це
[.NET 11 Preview 6](https://dotnet.microsoft.com/en-us/download/dotnet/11.0)
(`11.0.0-preview.6.26359.118`), а не фінальний реліз. AOT налаштовано офіційною
опцією [`OptimizationPreference=Speed`](https://learn.microsoft.com/en-us/dotnet/core/deploying/native-aot/optimizing).

Розрив між standalone .NET і native .NET показує ціну мінімального C++ EE,
neutral handles та непрямих викликів. Так само `c-shared` платить за кожен C ABI
перехід. Native-колонки включають compiler/runtime integration, тому це вже не
ізольоване порівняння алгоритмів GC. До того ж C# `Node` займає більше пам'яті
через object header, ніж 24-байтовий Go `node`, хоча логічний граф однаковий.

## Нотатка про shadow-address mapping

ThreadSanitizer зберігає metadata про доступи до пам'яті у великій shadow-memory
області: адреса програми математично відображається на адресу її shadow record.
Помилка `unexpected memory mapping` означає конфлікт layout віртуального
address space з областю, яку очікує TSan. Це проблема середовища запуску
санітайзера, а не ознака пошкодження heap або механізм Go GC. ASan/UBSan і
повторні concurrent stress runs проходять; TSan слід повторити на сумісному
host.

## Зведення порівнянь

Рахунок нижче — кількість виграних сценаріїв із восьми, а не універсальний
рейтинг мов. Він лише стисло підсумовує саме цей workload на цьому host.

| Порівняння | Рахунок | Що з цього видно |
| --- | ---: | --- |
| C++ Go port vs .NET 10 standalone | 6:2 | У neutral C++ host Go design виграє allocation/root-heavy профілі, .NET — великі живі графи |
| C++ Go port vs Native Go | 0:8 | Compiler, scheduler, per-P allocator і решта інтеграції Go runtime мають велику ціну |
| Go `c-shared` vs Native Go | 0:8 | Fine-grained C ABI boundary домінує над вартістю самого GC |
| Go `c-shared` vs C++ Go port | 2:6 | Нативний GC не гарантує швидший результат, якщо кожна операція перетинає ABI |
| .NET 10 standalone vs .NET 11 JIT/PGO | 0:8 | Мінімальний EE та neutral handles значно дорожчі за повну інтеграцію CLR і JIT |
| Native Go vs .NET 11 JIT/PGO | 1:7 | У цій матриці JIT/PGO програв лише `growing chain` |
| Native Go vs .NET 11 NativeAOT | 0:8 | NativeAOT був швидшим у кожному з восьми профілів |
| .NET 11 JIT/PGO vs NativeAOT | 1:7 | NativeAOT виграв сім профілів; JIT/PGO — `write churn` |

## Висновки

- **На цьому host найшвидшим виявився .NET 11 NativeAOT/Speed:** сім перемог
  із восьми. У `write churn` найкращим був .NET 11 JIT/PGO.
- **У standalone-порівнянні C++ Go port виграв 6:2.** Йому особливо допомогли
  коротке життя об'єктів, дешеве перевикористання root slots і відсутність
  pointer scanning. .NET переконливо виграв профілі з великим живим графом.
- **Рідний runtime суттєво змінює картину.** Native Go випередив свій C++ port
  у всіх тестах; обидва native .NET варіанти так само випередили standalone
  .NET. GC не варто оцінювати окремо від compiler і runtime integration.
- **Виклик Go з C++ технічно працює, але API має бути грубозернистим.**
  `c-shared` передає керування пам'яттю справжньому Go GC, однак три ABI
  переходи на ітерацію перекривають виграш від нативної реалізації.
- **Це не остаточний рейтинг Go та .NET.** Escape analysis, реальні типи,
  allocation rate, кількість mutator-ів, latency requirements і memory pressure
  можуть суттєво змінити результат прикладної програми.

Standalone GC не існує у вакуумі. На результат впливають allocator fast paths,
write barriers, root representation, scheduler, safepoints, compiler stack
maps і escape analysis. Наші тести показують, що C++ порт Go GC уже близький до
нативного runtime на базовому steady-state workload, але на складніших графах
розрив може бути великим. Реальна продуктивність визначається зв'язкою **мова +
компілятор + runtime + GC**, а не лише алгоритмом collector-а.

Деталі реалізації та команди відтворення:
[`docs/go-gc-port.md`](go-gc-port.md) і [`README.md`](../README.md).
