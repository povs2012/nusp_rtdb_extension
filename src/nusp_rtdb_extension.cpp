#define DUCKDB_EXTENSION_MAIN

#include "nusp_rtdb_extension.hpp"
#include "duckdb.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/function/scalar_function.hpp"
#include "duckdb/planner/filter/optional_filter.hpp"
#include "duckdb/planner/filter/in_filter.hpp"
#include <duckdb/parser/parsed_data/create_scalar_function_info.hpp>
#include "object_pool.h"
#include "elog.h"
#include "iconv.hpp"
#include "rtdb/rtdb_base_nusp.h"

namespace duckdb {
class RtdbPool : public ObjectPool<RTDB_ClientBase_Nusp>
{
public:
    static RtdbPool& instance()
    {
        static RtdbPool pool;
        return pool;
    }

private:
    RtdbPool(): ObjectPool(2, 20)
    {
    }
};

struct NuspRtdbBindData : public TableFunctionData {
    std::string ctx_app_name;
    std::string table_name;
    std::vector<std::string> col_names;
    bool finished = false;
};

struct NuspRtdbLocalState : public LocalTableFunctionState {
    vector<column_t> column_ids;
    TableFilterSet* filterSet;

    TwoDimArray twoDimArray;
    uint32_t read_index = 0;
};

static LogicalType toDuckdbType(int32_t type) {
    switch (type)
    {
    // case DATA_STRING_TYPE:
    // case DATA_BINARY_TYPE:
    // case DATA_STD_STRING_TYPE:
    // case DATA_CLASS_TYPE:
    //     return LogicalType::VARCHAR;
    
    case DATA_INT32_TYPE:
    case DATA_CHAR_TYPE:
    case DATA_INT8_TYPE:
    case DATA_UINT8_TYPE:
    case DATA_INT16_TYPE:
    case DATA_UINT16_TYPE:
    case DATA_BOOL_TYPE:
        return LogicalType::INTEGER;
    case DATA_DATETIME_TYPE:
        return LogicalType::TIMESTAMP_S;
    case DATA_INT64_TYPE:
        return LogicalType::BIGINT;
    case DATA_DOUBLE_TYPE:
        return LogicalType::DOUBLE;
    case DATA_FLOAT_TYPE:
        return LogicalType::FLOAT;
    case DATA_UINT32_TYPE:
        return LogicalType::UINTEGER;
    case DATA_UINT64_TYPE:
        return LogicalType::UBIGINT;
    // case DATA_RTDB_KEY_TYPE:
    //     return LogicalType::UHUGEINT;
    default:
        return LogicalType::VARCHAR;
    }
}

static std::string gbk_to_utf8(const std::string& gbk_str)
{
    try
    {
        const iconvpp::converter conv("UTF-8", "GBK");
        std::string utf8_str;
        conv.convert(gbk_str, utf8_str);
        return utf8_str;
    }
    catch (const std::exception &e)
    {
        log_error("gbk to utf8 error, %s", e.what());
        throw InvalidInputException("GBK to UTF-8 failed");
    }
}

static unique_ptr<FunctionData> NuspRtdbBind(ClientContext &context, TableFunctionBindInput &input,
                                           vector<LogicalType> &return_types, vector<string> &names) {
    auto bind = make_uniq<NuspRtdbBindData>();
    bind->ctx_app_name = input.inputs[0].GetValue<string>();
    bind->table_name = input.inputs[1].GetValue<string>();
    
    auto rtdb_ptr = RtdbPool::instance().get();
    int ret = rtdb_ptr->Init();
    if (ret < 0) {
        throw ConnectionException("Rtdb init failed(%d)", ret);
    }
    ret = rtdb_ptr->Open(bind->ctx_app_name.c_str());
    if (ret < 0) {
        throw ConnectionException("Rtdb open %s failed(%d)", bind->ctx_app_name, ret);
    }
    RTDB_TablePubInfo tableInfo;
    ret = rtdb_ptr->GetTableStructure(bind->table_name.c_str(), tableInfo);
    if (ret < 0 || tableInfo.column_count == 0) {
        log_error("GetTableStructure %s failed(%d)", bind->table_name.c_str(), ret);
        throw ConnectionException("GetTableStructure - table \"%s\" failed(%d)", bind->table_name, ret);
    }
    for (const auto & colInfo : tableInfo.column_list) {
        names.push_back(colInfo.name);
        return_types.push_back(toDuckdbType(colInfo.type));
    }

    bind->col_names = names;
    return std::move(bind);
}

static unique_ptr<LocalTableFunctionState> NuspRtdbInitLocalState(ExecutionContext &context, TableFunctionInitInput &input, GlobalTableFunctionState *global_state) {
    auto local = make_uniq<NuspRtdbLocalState>();
    if (input.column_ids.size() == 1 && input.column_ids[0] == DConstants::INVALID_INDEX){
        local->column_ids.push_back(0);
    } else {
        local->column_ids = input.column_ids;
    }
    local->filterSet = input.filters.get();
    return std::move(local);
}

static string TransformFilter(const string &column_name, TableFilter &filter) {
	switch (filter.filter_type) {
        case TableFilterType::OPTIONAL_FILTER: {
            auto &optional_filter = filter.Cast<OptionalFilter>();
            return TransformFilter(column_name, *optional_filter.child_filter);
        }
        case TableFilterType::DYNAMIC_FILTER: {
            return string();
        }
        case TableFilterType::IN_FILTER: {
            auto& in_filter = filter.Cast<InFilter>();
            set<duckdb::Value> values(in_filter.values.begin(), in_filter.values.end());
            duckdb::vector<std::string> in_list;
            for (auto &val : values) {
                in_list.push_back(column_name + '=' + val.ToSQLString());
            }
            return StringUtil::Join(in_list, " OR ");
        }
        default:
            return filter.ToString(column_name);
	}
}

static void NuspRtdbScanFunction(ClientContext &context, TableFunctionInput &input, DataChunk &output) {
    auto &bind = input.bind_data->CastNoConst<NuspRtdbBindData>();
    if (bind.finished) {
        return;
    }

    log_debug("read data from %s", bind.table_name.c_str());
    auto &local = input.local_state->Cast<NuspRtdbLocalState>();

    if (local.read_index == 0) {
        duckdb::vector<std::string> columns;
        for(auto &column_id : local.column_ids) {
            const auto& col_name = bind.col_names[column_id];
            log_debug("select columns: col_name=%s", col_name.c_str());
            columns.push_back(col_name);
        }

        if (columns.empty()) {
            columns.push_back(bind.col_names[0]);
        }

        duckdb::vector<std::string> conditions;
        if (local.filterSet && !local.filterSet->filters.empty()) {
            log_debug("parse filterSet");
            for (auto &pair : local.filterSet->filters) {
                auto column_id = local.column_ids[pair.first];
                const auto& col_name = bind.col_names[column_id];
                log_debug("conditions: column_id=%d, col_name=%s", column_id, col_name.c_str());
                const auto& filter = pair.second;
                string condition = TransformFilter(col_name, *filter);
                if (!condition.empty())
                    conditions.push_back(condition);
            }
        }

        auto rtdb_ptr = RtdbPool::instance().get();
        int ret = rtdb_ptr->Init();
        if (ret < 0) {
            throw ConnectionException("Rtdb init failed(%d)", ret);
        }
        ret = rtdb_ptr->Open(bind.ctx_app_name.c_str());
        if (ret < 0) {
            throw ConnectionException("Rtdb open %s failed(%d)", bind.ctx_app_name, ret);
        }
        string where = StringUtil::Join(conditions, " and ");
        log_debug("where = %s", where.c_str());
        ret = rtdb_ptr->Select(bind.table_name.c_str(), StringUtil::Join(columns, ",").c_str(), where.c_str(), local.twoDimArray);
        if (ret < 0) {
            throw ConnectionException("RtdbSelect - table \"%s\" failed(%d)", bind.table_name, ret);
        }
    }
  
    idx_t row_count = 0;
    auto& twoDimArray = local.twoDimArray;
    for (uint32_t i = local.read_index; i < twoDimArray.Row(); i++)
    {
        for (uint32_t j = 0; j < twoDimArray.Column(); j++)
        {
            idx_t row_idx = i - local.read_index;
            auto col_idx = local.column_ids[j];
            auto &out_vec = output.data[col_idx];
            
            switch (out_vec.GetType().id())
            {
                case LogicalType::DOUBLE:
                    output.SetValue(col_idx, row_idx, duckdb::Value::DOUBLE(twoDimArray[i][j].f64_val));
                    break;
                case LogicalType::FLOAT:
                    output.SetValue(col_idx, row_idx, duckdb::Value::FLOAT(twoDimArray[i][j].f32_val));
                    break;
                case LogicalType::INTEGER:
                    output.SetValue(col_idx, row_idx, duckdb::Value::INTEGER(twoDimArray[i][j].i32_val));
                    break;
                case LogicalType::UINTEGER:
                    output.SetValue(col_idx, row_idx, duckdb::Value::UINTEGER(twoDimArray[i][j].ui32_val));
                    break;
                case LogicalType::BIGINT:
                    output.SetValue(col_idx, row_idx, duckdb::Value::BIGINT(twoDimArray[i][j].i64_val));
                    break;
                case LogicalType::UBIGINT:
                    output.SetValue(col_idx, row_idx, duckdb::Value::UBIGINT(twoDimArray[i][j].ui64_val));
                    break;
                case LogicalType::TIMESTAMP_S:
                    output.SetValue(col_idx, row_idx, duckdb::Value::TIMESTAMPSEC(timestamp_sec_t(twoDimArray[i][j].i64_val)));
                    break;
                case LogicalType::UHUGEINT:
                    output.SetValue(col_idx, row_idx, duckdb::Value(twoDimArray[i][j].str_val));     
                    break;
                default:
                    output.SetValue(col_idx, row_idx, duckdb::Value(gbk_to_utf8(twoDimArray[i][j].ToStr())));
                    break;
            }
        }
        row_count++;
        if (row_count == STANDARD_VECTOR_SIZE){
            output.SetCardinality(row_count);
            local.read_index += row_count;
            return;
        }
    }
    output.SetCardinality(row_count);
    local.read_index += row_count;
    twoDimArray.Clear();
    bind.finished = true;
}

class NuspRtdbTableFunction : public TableFunction
{
private:
    /* data */
public:
    NuspRtdbTableFunction()
    : TableFunction("nusp_rtdb", {LogicalType::VARCHAR, LogicalType::VARCHAR}, NuspRtdbScanFunction, NuspRtdbBind, nullptr, NuspRtdbInitLocalState)
    {
        filter_pushdown = true;
        filter_prune = true;
    }
};

static void LoadInternal(ExtensionLoader &loader) {
	// Register a scalar function
	NuspRtdbTableFunction rtdb_func;
	loader.RegisterFunction(rtdb_func);
}

void NuspRtdbExtension::Load(ExtensionLoader &loader) {
	LoadInternal(loader);
}
std::string NuspRtdbExtension::Name() {
	return "nusp_rtdb";
}

std::string NuspRtdbExtension::Version() const {
#ifdef EXT_VERSION_NUSP_RTDB
	return EXT_VERSION_NUSP_RTDB;
#else
	return "";
#endif
}

} // namespace duckdb

extern "C" {

DUCKDB_CPP_EXTENSION_ENTRY(nusp_rtdb, loader) {
	duckdb::LoadInternal(loader);
}
}
