#pragma once

#include "core/DbType.h"

#include <QList>
#include <QString>
#include <QStringList>

// SPEC §6.6. Operators are a registry table; UI combo, value-field enablement
// and SQL generation all read the same row.
enum class FilterOp {
    Eq, Ne, Lt, Gt, Le, Ge,
    In, NotIn,
    IsNull, IsNotNull,
    Between, NotBetween,
    Like,
    Contains, NotContains, ContainsCs, NotContainsCs,
    StartsWith, EndsWith, StartsWithCs, EndsWithCs,
};

enum class FilterArity { None, One, List, Range };

struct FilterOpInfo {
    FilterOp op;
    const char *label;  // shown in the combo (translated via QCoreApplication::translate("Filter", label))
    const char *group;  // combo section header
    FilterArity arity;
};

const QList<FilterOpInfo> &filterOps();
const FilterOpInfo &filterOpInfo(FilterOp op);

enum class FilterTarget { Column, AnyColumn, RawSql };

struct FilterCondition {
    bool enabled = true;
    FilterTarget target = FilterTarget::Column;
    QString column;  // FilterTarget::Column
    FilterOp op = FilterOp::Eq;
    QString value;
};

namespace FilterSql {

// One condition to SQL; empty when it cannot produce a predicate (e.g. empty RawSql).
QString predicate(const FilterCondition &condition, const QStringList &allColumns, DbType type = DbType::MySql);
// Enabled conditions joined with AND. Empty when nothing applies.
QString whereClause(const QList<FilterCondition> &conditions, const QStringList &allColumns,
                    DbType type = DbType::MySql);

struct SelectSpec {
    QString database;
    QString table;
    QString where;     // without the WHERE keyword
    QString orderBy;   // column name, empty for none
    int limit = 300;   // 0 selects every row, without paging
    int offset = 0;
    bool descending = false;  // for orderBy
    QString thenBy;    // tie-break column (the key) so that paging stays stable; empty for none
    DbType type = DbType::MySql;
};
QString select(const SelectSpec &spec);
QString count(const SelectSpec &spec);

} // namespace FilterSql
