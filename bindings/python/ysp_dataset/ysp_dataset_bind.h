/* ysp_dataset_bind.h - the enum table that ysp.dataset (Python,
 * ysp_dataset_ext.c) and ysp_dataset (MEX, bindings/mex/ysp_dataset.c) share
 * (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/dataset.h and with
 * bindings/share/ on the include path. Python makes its class from this
 * table and MEX takes the same names, so the two cannot spell a value
 * differently (docs/bindings.md, "One way: enums").
 *
 * The set is ysp/trials.h's ytr_col_type, the type of a data file's column,
 * less YTR_COL_CHARS (a fixed char array in a bound struct, which a binding
 * has no use for). It is not ysp.trials' ColumnType, ysp/table.h's ytb_type
 * (the type of a conditions table's column): other members and values. The
 * names are one per value: "time" for YTR_COL_TIME_NS (its values are
 * seconds here, and its name ends in _s), the others the C suffixes in lower
 * case. The bindings took "float" and "str" as second names until
 * ysp-dataset 0.4.0.1 and MEX 2.0.0.
 */
#ifndef YSP_DATASET_BIND_H
#define YSP_DATASET_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ydsb_m_col_type[] = {
    { "int", YTR_COL_INT }, { "int64", YTR_COL_INT64 }, { "double", YTR_COL_DOUBLE }, { "bool", YTR_COL_BOOL },
    { "string", YTR_COL_STRING }, { "time", YTR_COL_TIME_NS }, { "const", YTR_COL_CONST }
};

static const ysp_enum ydsb_e_col_type =
    YSP_ENUM_DEF("ysp.dataset", "ColType", 0, ydsb_m_col_type,
                 "A data file column's type (ytr_col_type): TIME is seconds (the name ends in _s), CONST the same "
                 "text on every row. Not ysp.trials.ColumnType, a conditions table's.");

#endif /* YSP_DATASET_BIND_H */
