#pragma once

// The kind of server a connection talks to. Decides the SQL dialect and the client library.
enum class DbType { MySql, PostgreSql, Sqlite, SqlServer };
