# Переписывание daqn на daqn

Цель: self-hosted компилятор daqn, написанный на daqn и собираемый текущим
компилятором. Компоненты лежат в `selfhost/`, тесты в `tests/pos`.

## Готовые компоненты

| Файл | Назначение |
|------|------------|
| `selfhost/lexer.dqn` | Лексер: `TokenKind`, `Token`, `LexResult`, `lex`, `lex_into`, `token_kind_name`; ключевые слова, числа, строки/символы с экранированием, операторы, `//` и вложенные `/* */`, `line:col`, ошибки без паники |
| `selfhost/driver.dqn` | Драйвер фронтенда: `compile_source/compile_file/compile_project`, рекурсивная загрузка импортов в порядке C++-компилятора, дедупликация/защита от циклов, объединение AST и sema, `DriverResult { prog, sema, files, spans, errors }`, диагностика `file:line:col: error: ...` |
| `selfhost/driver_cli.dqn` | CLI-обёртка `run_cli(argc, argv)`: `check <files...> [-I dir]`, `--help`, `--version`, коды возврата, заглушка `build` для будущего codegen |
| `selfhost/codegen.dqn` | Генератор кода `AST + Sema -> AT&T-листинг -> X64 -> ELF-объект`: функции/параметры System V, локалы, арифметика/float/указатели/массивы/срезы/структуры, управление и циклы, match/tagged enum, defer, asm, вызовы/рекурсия/PLT/syscall, лямбды/closures, классы/vtable/интерфейсы/itable, глобалы/строки; `CodegenResult` с листингом/байтами объекта/`.text` |
| `selfhost/selfcheck.dqn` | Стресс-проверка фронтенда по реальным `selfhost/*.dqn`: lexer tokens, parse, sema/driver, отчёт об ошибках; сейчас 8/8 файлов проходят |
| `selfhost/ast.dqn` | AST-типы (`Program`, `Item`, `Func`, `Param`, `Field`, `StructDef`, `EnumDef`, `Stmt`, `Expr`, `TypeNode`, `MatchArm`), перечисления видов и `dump_program` для детерминированного дампа |
| `selfhost/parser.dqn` | Рекурсивный парсер `parse(source) -> ParseResult` и `ast_dump`: типы, выражения с приоритетами, инструкции, `let`/`const`, функции/generic/extern/naked/noinline, структуры, классы/наследование/виртуальные методы, интерфейсы, обычные и размеченные/generic enum, match, asm, static_assert, импорты |
| `selfhost/sema.dqn` | Семантический анализ поверх AST/parser: `SemaCtx`, типы (`Type`), структуры/классы/интерфейсы/размеченные enum, генерики, области видимости, символы, вызовы/литералы/захваты, `analyze/analyze_source/analyze_file`, ошибки `SemaResult` с `line:col`, аннотации AST для codegen |
| `selfhost/x64.dqn` | Кодировщик x86-64 и сборка AT&T-листинга: регистры/память/SIB/RIP-relative, ALU/сдвиги/imul/div, переходы/вызовы, SSE2, `lock`, атомарные, директивы `.globl/.weak/.type/.size/.loc/.byte../ascii/.align/.org`, метки и фиксапы/релокации; `assemble`, `to_elf_object`, `save_object`. Содержит встроенный self-contained ELF-писатель (`X64ElfSymbol`), чтобы не конфликтовать с `class Symbol` из `sema.dqn` |
| `selfhost/elf.dqn` | ELF64 ET_REL писатель: секции `.text/.rodata/.data/.bss`, `.symtab/.strtab/.shstrtab`, local/global/weak/hidden/undefined символы, `.rela.*` (R_X86_64_64/PC32/PLT32/32/16), `resolve_local_pc32`, `ElfObject.to_bytes/save`; проверен `readelf`, `ld` и линковкой с C |

## Вспомогательные библиотеки

`std/string.dqn`, `std/vec.dqn` (`Vector<T>`), `std/hash.dqn` (`Table<K, V>`),
`std/fileio.dqn`, `std/path.dqn`, `std/args.dqn`, `std/result.dqn`
(`Option<T>`, `Result<T, E>`), `std/test.dqn`, `std/fs.dqn`, `std/process.dqn`,
`std/format.dqn`.

## Тесты

- `tests/pos/selfhost_lexer.dqn`
- `tests/pos/selfhost_parser.dqn`
- `tests/pos/selfhost_sema.dqn`
- `tests/pos/selfhost_x64.dqn`
- `tests/pos/selfhost_elf.dqn`
- `tests/pos/selfhost_driver.dqn`
- `tests/pos/selfhost_cli.dqn`
- `tests/pos/selfhost_codegen.dqn`
- `tests/pos/selfhost_selfcheck.dqn`
- общий журнал и целевой файл: `selfhost/CHAT.md`, `selfhost/e2e_test.dqn`

## Текущий результат

`selfhost/codegen.dqn` компилирует `selfhost/e2e_test.dqn` (`add`, `main`) в
ELF64-объект (`/tmp/daqn_selfhost_e2e.o` в тесте); после линковки `cc`
исполняемый файл возвращает 42. `selfhost/selfcheck.dqn` читает и прогоняет
parse+sema по `lexer.dqn`, `ast.dqn`, `parser.dqn`, `sema.dqn`, `x64.dqn`,
`elf.dqn`, `driver.dqn`, `codegen.dqn`: 8/8 проходят. Парсер принимает
ключевые слова как идентификаторы в позициях имён (как C++-парсер).
- инструменты: `tests/tools/run.sh` (`daqn test`, `-g`, `.debug_line`).

## Что осталось

- Полная интеграция `driver_cli` + `codegen` (команда `build`, линковка через
  `cc`, установка `daqn`), расширение codegen (defer на break/continue,
  interface upcast, глобальные статические инициализаторы, оптимизации),
  покрытие большего числа инструкций/директив в x64.
- Устранение ограничений Sema/codegen, выявленных при компиляции более
  крупных программ (вложенные захваты, generics и т.д.).
- Bootstrap: собрать self-hosted версию компилятора текущим daqn, затем
  самосборка (`daqn` собирает `daqn`, результаты совпадают на тестах).
