# Bundled database libraries

- SQLite 3.54.1 is compiled from the bundled amalgamation (`Includes/sqlite3`) and is in the public domain.
  [SQLite source and downloads](https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip).
- MariaDB Connector/C 3.4.11 is statically linked under LGPL 2.1. The bundled Windows x64
  library uses Schannel and the dynamic MSVC runtime (`x64-windows-static-md`). To relink
  Permissions, rebuild this project with compatible Connector/C headers and a replacement
  `Permissions/Libs/libmariadb.lib`. The connector license is in `Includes/mysql/COPYING.libmariadb`.
  [Connector/C 3.4.11 source](https://github.com/mariadb-corporation/mariadb-connector-c/tree/v3.4.11).
- zlib 1.3.2 is linked for Connector/C. Its license is in `Libs/LICENSE-zlib.txt`.
  [zlib 1.3.2 source](https://github.com/madler/zlib/tree/v1.3.2).
- SQLiteCpp 3.3.3 (MIT) is compiled from `Includes/SQLiteCpp` and `Permissions/Private/SQLiteCpp`. Its license is in
  `Includes/SQLiteCpp/LICENSE-SQLiteCpp.txt`. [SQLiteCpp 3.3.3 source](https://github.com/SRombauts/SQLiteCpp/tree/3.3.3).
