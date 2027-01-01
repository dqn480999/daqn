# Переписывание daqn на daqn

Цель: self-hosted компилятор daqn, написанный на daqn и собираемый текущим
компилятором. Компоненты лежат в `selfhost/`, тесты в `tests/pos`.

## Готовые компоненты

| Файл | Назначение |
|------|------------|
| `selfhost/lexer.dqn` | Лексер: `TokenKind`, `Token`, `LexResult`, `lex`, `lex_into`, `token_kind_name`; ключевые слова, числа, строки/символы с экранированием, операторы, `//` и вложенные `/* */`, `line:col`, ошибки без паники |
| `selfhost/ast.dqn` | AST-типы (`Program`, `Item`, `Func`, `Param`, `Field`, `StructDef`, `EnumDef`, `Stmt`, `Expr`, `TypeNode`, `MatchArm`), перечисления видов и `dump_program` для детерминированного дампа |
| `selfhost/parser.dqn` | Рекурсивный парсер `parse(source) -> ParseResult` и `ast_dump`: типы, выражения с приоритетами, инструкции, `let`/`const`, функции/generic/extern/naked/noinline, структуры, классы/наследование/виртуальные методы, интерфейсы, обычные и размеченные/generic enum, match, asm, static_assert, импорты |
| `selfhost/elf.dqn` | ELF64 ET_REL писатель: секции `.text/.rodata/.data/.bss`, `.symtab/.strtab/.shstrtab`, local/global/weak/hidden/undefined символы, `.rela.*` (R_X86_64_64/PC32/PLT32/32/16), `resolve_local_pc32`, `ElfObject.to_bytes/save`; проверен `readelf`, `ld` и линковкой с C |

## Вспомогательные библиотеки

`std/string.dqn`, `std/vec.dqn` (`Vector<T>`), `std/hash.dqn` (`Table<K, V>`),
`std/fileio.dqn`, `std/path.dqn`, `std/args.dqn`, `std/result.dqn`
(`Option<T>`, `Result<T, E>`), `std/test.dqn`, `std/fs.dqn`, `std/process.dqn`,
`std/format.dqn`.

## Тесты

- `tests/pos/selfhost_lexer.dqn`
- `tests/pos/selfhost_parser.dqn`
- `tests/pos/selfhost_elf.dqn`
- инструменты: `tests/tools/run.sh` (`daqn test`, `-g`, `.debug_line`).

## Что осталось

- Семантический анализатор и таблицы типов/символов на daqn.
- Кодировщик инструкций x86-64 и генератор кода на daqn.
- Сборка исполняемых файлов и линковка/вызов `cc` из self-hosted драйвера.
- Bootstrap: сначала компиляция self-hosted версии текущим daqn, затем
  самосборка (`daqn` собирает `daqn` и результаты совпадают на тестах).
