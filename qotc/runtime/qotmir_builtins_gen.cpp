// 由 qotc/tools/gen_mir_builtins.py 从 builtins_gen.cpp 生成 —— 请勿手改。
// 单一真相源 = builtins.toml；V16 布局与 qotmir_rt.cpp 逐位一致（含非平凡拷贝控制）。
#include <cstddef>
#include <cstdint>
#include <cstring>

#define QRT_V16_U_BYTES(v) \
    (reinterpret_cast<char*>(const_cast<void*>( \
        static_cast<const volatile void*>(&(v).u))))

struct V16 {
    uint8_t t;
    uint8_t pad[7];
    union { double d; long long i; void* p; } u;
    V16() = default;
    V16(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
    }
    V16& operator=(const V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
    V16& operator=(const volatile V16& o) {
        t = o.t;
        std::memcpy(QRT_V16_U_BYTES(*this), QRT_V16_U_BYTES(o), 8);
        return *this;
    }
};
#undef QRT_V16_U_BYTES
static_assert(sizeof(V16) == 16, "V16 must be 16 bytes");
static_assert(offsetof(V16, u) == 8, "V16 payload at offset 8");

extern "C" {
V16 qotrt_null_v();
void qotrt_output(V16*, int);
V16 qotrt_for_keys(V16 *, int);
V16 qotrt_is_number(V16 *, int);
V16 qotrt_iter_len(V16 *, int);
V16 qotrt_obj_new(V16 *, int);
V16 qotrt_acos(V16 *, int);
V16 qotrt_args_get(V16 *, int);
V16 qotrt_arr_clear(V16 *, int);
V16 qotrt_arr_concat(V16 *, int);
V16 qotrt_arr_contains(V16 *, int);
V16 qotrt_arr_copy(V16 *, int);
V16 qotrt_arr_count(V16 *, int);
V16 qotrt_arr_eq(V16 *, int);
V16 qotrt_arr_filter(V16 *, int);
V16 qotrt_arr_flatten(V16 *, int);
V16 qotrt_arr_from(V16 *, int);
V16 qotrt_arr_get(V16 *, int);
V16 qotrt_arr_index_of(V16 *, int);
V16 qotrt_arr_insert(V16 *, int);
V16 qotrt_arr_join(V16 *, int);
V16 qotrt_arr_len(V16 *, int);
V16 qotrt_arr_map(V16 *, int);
V16 qotrt_arr_max(V16 *, int);
V16 qotrt_arr_min(V16 *, int);
V16 qotrt_bi_arr_new(V16 *, int);
V16 qotrt_arr_new_n(V16 *, int);
V16 qotrt_arr_pop(V16 *, int);
V16 qotrt_bi_arr_push(V16 *, int);
V16 qotrt_arr_reduce(V16 *, int);
V16 qotrt_arr_remove(V16 *, int);
V16 qotrt_arr_remove_at(V16 *, int);
V16 qotrt_arr_reverse(V16 *, int);
V16 qotrt_arr_set(V16 *, int);
V16 qotrt_arr_slice(V16 *, int);
V16 qotrt_arr_sort(V16 *, int);
V16 qotrt_arr_sort_by(V16 *, int);
V16 qotrt_arr_sum(V16 *, int);
V16 qotrt_arr_unique(V16 *, int);
V16 qotrt_asin(V16 *, int);
V16 qotrt_atan(V16 *, int);
V16 qotrt_atan2(V16 *, int);
V16 qotrt_bit_and(V16 *, int);
V16 qotrt_bit_not(V16 *, int);
V16 qotrt_bit_or(V16 *, int);
V16 qotrt_bit_shl(V16 *, int);
V16 qotrt_bit_shr(V16 *, int);
V16 qotrt_bit_xor(V16 *, int);
V16 qotrt_bytes_byte_at(V16 *, int);
V16 qotrt_bytes_concat(V16 *, int);
V16 qotrt_bytes_eq(V16 *, int);
V16 qotrt_bytes_find(V16 *, int);
V16 qotrt_bytes_from_base64(V16 *, int);
V16 qotrt_bytes_from_hex(V16 *, int);
V16 qotrt_bytes_len(V16 *, int);
V16 qotrt_bytes_slice(V16 *, int);
V16 qotrt_bytes_to_base64(V16 *, int);
V16 qotrt_bytes_to_hex(V16 *, int);
V16 qotrt_char_at(V16 *, int);
V16 qotrt_char_index_byte(V16 *, int);
V16 qotrt_char_len(V16 *, int);
V16 qotrt_char_lower(V16 *, int);
V16 qotrt_char_slice(V16 *, int);
V16 qotrt_char_upper(V16 *, int);
V16 qotrt_input(V16 *, int);
V16 qotrt_cos(V16 *, int);
V16 qotrt_cwd(V16 *, int);
V16 qotrt_cwd_set(V16 *, int);
V16 qotrt_dict_clear(V16 *, int);
V16 qotrt_dict_copy(V16 *, int);
V16 qotrt_dict_del(V16 *, int);
V16 qotrt_dict_from(V16 *, int);
V16 qotrt_dict_get(V16 *, int);
V16 qotrt_dict_get_or(V16 *, int);
V16 qotrt_dict_get_path(V16 *, int);
V16 qotrt_dict_has(V16 *, int);
V16 qotrt_dict_invert(V16 *, int);
V16 qotrt_dict_items(V16 *, int);
V16 qotrt_dict_keys(V16 *, int);
V16 qotrt_dict_len(V16 *, int);
V16 qotrt_dict_merge(V16 *, int);
V16 qotrt_bi_dict_new(V16 *, int);
V16 qotrt_dict_set(V16 *, int);
V16 qotrt_dict_set_path(V16 *, int);
V16 qotrt_dict_update(V16 *, int);
V16 qotrt_dict_values(V16 *, int);
V16 qotrt_dir_list(V16 *, int);
V16 qotrt_dir_mkdir(V16 *, int);
V16 qotrt_dir_mkdirs(V16 *, int);
V16 qotrt_dir_remove(V16 *, int);
V16 qotrt_dir_size(V16 *, int);
V16 qotrt_env_expand(V16 *, int);
V16 qotrt_env_get(V16 *, int);
V16 qotrt_env_list(V16 *, int);
V16 qotrt_env_set(V16 *, int);
V16 qotrt_env_unset(V16 *, int);
V16 qotrt_err(V16 *, int);
V16 qotrt_err_val(V16 *, int);
V16 qotrt_exp(V16 *, int);
V16 qotrt_ffi_abi_version(V16 *, int);
V16 qotrt_ffi_call(V16 *, int);
V16 qotrt_ffi_call_v(V16 *, int);
V16 qotrt_ffi_free(V16 *, int);
V16 qotrt_ffi_last_error(V16 *, int);
V16 qotrt_ffi_load(V16 *, int);
V16 qotrt_ffi_ptr(V16 *, int);
V16 qotrt_ffi_str(V16 *, int);
V16 qotrt_ffi_sym(V16 *, int);
V16 qotrt_file_close(V16 *, int);
V16 qotrt_file_copy(V16 *, int);
V16 qotrt_file_exists(V16 *, int);
V16 qotrt_file_flush(V16 *, int);
V16 qotrt_file_lock(V16 *, int);
V16 qotrt_file_mtime(V16 *, int);
V16 qotrt_file_open(V16 *, int);
V16 qotrt_file_read(V16 *, int);
V16 qotrt_file_read_all(V16 *, int);
V16 qotrt_file_remove(V16 *, int);
V16 qotrt_file_rename(V16 *, int);
V16 qotrt_file_seek(V16 *, int);
V16 qotrt_file_size(V16 *, int);
V16 qotrt_file_stat(V16 *, int);
V16 qotrt_file_sync(V16 *, int);
V16 qotrt_file_tell(V16 *, int);
V16 qotrt_file_truncate(V16 *, int);
V16 qotrt_file_write(V16 *, int);
V16 qotrt_file_write_at(V16 *, int);
V16 qotrt_glen(V16 *, int);
V16 qotrt_gtypes(V16 *, int);
V16 qotrt_h2_huffman(V16 *, int);
V16 qotrt_handle_valid(V16 *, int);
V16 qotrt_hostname(V16 *, int);
V16 qotrt_hypot(V16 *, int);
V16 qotrt_int_div(V16 *, int);
V16 qotrt_int_floor_div(V16 *, int);
V16 qotrt_int_mod(V16 *, int);
V16 qotrt_int_to_str(V16 *, int);
V16 qotrt_is_array(V16 *, int);
V16 qotrt_is_bool(V16 *, int);
V16 qotrt_is_dict(V16 *, int);
V16 qotrt_bi_is_err(V16 *, int);
V16 qotrt_is_handle(V16 *, int);
V16 qotrt_is_null(V16 *, int);
V16 qotrt_is_string(V16 *, int);
V16 qotrt_json_decode(V16 *, int);
V16 qotrt_json_encode(V16 *, int);
V16 qotrt_json_pretty(V16 *, int);
V16 qotrt_json_valid(V16 *, int);
V16 qotrt_log(V16 *, int);
V16 qotrt_log10(V16 *, int);
V16 qotrt_log2(V16 *, int);
V16 qotrt_num_abs(V16 *, int);
V16 qotrt_num_ceil(V16 *, int);
V16 qotrt_num_clamp(V16 *, int);
V16 qotrt_num_e(V16 *, int);
V16 qotrt_num_eq(V16 *, int);
V16 qotrt_num_floor(V16 *, int);
V16 qotrt_num_is_inf(V16 *, int);
V16 qotrt_num_is_nan(V16 *, int);
V16 qotrt_num_is_valid(V16 *, int);
V16 qotrt_num_max(V16 *, int);
V16 qotrt_num_min(V16 *, int);
V16 qotrt_num_pi(V16 *, int);
V16 qotrt_num_round(V16 *, int);
V16 qotrt_num_sign(V16 *, int);
V16 qotrt_num_to_str(V16 *, int);
V16 qotrt_num_to_str_int(V16 *, int);
V16 qotrt_num_trunc(V16 *, int);
V16 qotrt_numbers(V16 *, int);
V16 qotrt_path_basename(V16 *, int);
V16 qotrt_path_dirname(V16 *, int);
V16 qotrt_path_ext(V16 *, int);
V16 qotrt_path_is_absolute(V16 *, int);
V16 qotrt_path_is_dir(V16 *, int);
V16 qotrt_path_is_file(V16 *, int);
V16 qotrt_path_join(V16 *, int);
V16 qotrt_path_normalize(V16 *, int);
V16 qotrt_path_stem(V16 *, int);
V16 qotrt_plugin_call(V16 *, int);
V16 qotrt_plugin_free(V16 *, int);
V16 qotrt_plugin_load(V16 *, int);
V16 qotrt_plugin_names(V16 *, int);
V16 qotrt_proc_exit_code(V16 *, int);
V16 qotrt_proc_is_running(V16 *, int);
V16 qotrt_proc_kill(V16 *, int);
V16 qotrt_proc_pid(V16 *, int);
V16 qotrt_proc_run(V16 *, int);
V16 qotrt_proc_shell(V16 *, int);
V16 qotrt_proc_spawn(V16 *, int);
V16 qotrt_proc_wait(V16 *, int);
V16 qotrt_push(V16 *, int);
V16 qotrt_rand_int(V16 *, int);
V16 qotrt_rand_range(V16 *, int);
V16 qotrt_rand_seed(V16 *, int);
V16 qotrt_sin(V16 *, int);
V16 qotrt_socket_accept(V16 *, int);
V16 qotrt_socket_bind(V16 *, int);
V16 qotrt_socket_close(V16 *, int);
V16 qotrt_socket_connect(V16 *, int);
V16 qotrt_socket_listen(V16 *, int);
V16 qotrt_socket_local_addr(V16 *, int);
V16 qotrt_socket_new(V16 *, int);
V16 qotrt_socket_recv(V16 *, int);
V16 qotrt_socket_recv_line(V16 *, int);
V16 qotrt_socket_remote_addr(V16 *, int);
V16 qotrt_socket_resolve(V16 *, int);
V16 qotrt_socket_select(V16 *, int);
V16 qotrt_socket_send(V16 *, int);
V16 qotrt_socket_send_all(V16 *, int);
V16 qotrt_socket_set_nodelay(V16 *, int);
V16 qotrt_socket_set_timeout(V16 *, int);
V16 qotrt_socket_udp_new(V16 *, int);
V16 qotrt_socket_udp_recv(V16 *, int);
V16 qotrt_socket_udp_send(V16 *, int);
V16 qotrt_stderr_write(V16 *, int);
V16 qotrt_stdin_read_line(V16 *, int);
V16 qotrt_stdout_write(V16 *, int);
V16 qotrt_strings(V16 *, int);
V16 qotrt_str_byte_at(V16 *, int);
V16 qotrt_str_cmp(V16 *, int);
V16 qotrt_str_contains(V16 *, int);
V16 qotrt_str_count(V16 *, int);
V16 qotrt_str_empty(V16 *, int);
V16 qotrt_str_ends_with(V16 *, int);
V16 qotrt_str_eq_ignore_case(V16 *, int);
V16 qotrt_str_find(V16 *, int);
V16 qotrt_str_format(V16 *, int);
V16 qotrt_str_hash(V16 *, int);
V16 qotrt_str_index_of_any(V16 *, int);
V16 qotrt_str_join(V16 *, int);
V16 qotrt_str_len(V16 *, int);
V16 qotrt_str_lower(V16 *, int);
V16 qotrt_str_ltrim(V16 *, int);
V16 qotrt_str_pad_left(V16 *, int);
V16 qotrt_str_pad_right(V16 *, int);
V16 qotrt_str_repeat(V16 *, int);
V16 qotrt_str_replace(V16 *, int);
V16 qotrt_str_replace_n(V16 *, int);
V16 qotrt_str_reverse(V16 *, int);
V16 qotrt_str_rfind(V16 *, int);
V16 qotrt_str_rtrim(V16 *, int);
V16 qotrt_str_slice(V16 *, int);
V16 qotrt_str_split(V16 *, int);
V16 qotrt_str_split_lines(V16 *, int);
V16 qotrt_str_split_n(V16 *, int);
V16 qotrt_str_starts_with(V16 *, int);
V16 qotrt_str_starts_with_any(V16 *, int);
V16 qotrt_str_to_int(V16 *, int);
V16 qotrt_str_to_num(V16 *, int);
V16 qotrt_str_trim(V16 *, int);
V16 qotrt_str_upper(V16 *, int);
V16 qotrt_str_utf8_valid(V16 *, int);
V16 qotrt_tan(V16 *, int);
V16 qotrt_time_date_parts(V16 *, int);
V16 qotrt_time_make(V16 *, int);
V16 qotrt_time_monotonic(V16 *, int);
V16 qotrt_time_monotonic_ms(V16 *, int);
V16 qotrt_time_monotonic_us(V16 *, int);
V16 qotrt_time_now(V16 *, int);
V16 qotrt_time_now_ms(V16 *, int);
V16 qotrt_time_now_us(V16 *, int);
V16 qotrt_time_parse(V16 *, int);
V16 qotrt_time_sleep_ms(V16 *, int);
V16 qotrt_time_strftime(V16 *, int);
V16 qotrt_time_utc_parts(V16 *, int);
V16 qotrt_time_zone_offset(V16 *, int);
V16 qotrt_tls_alpn(V16 *, int);
V16 qotrt_tls_cipher(V16 *, int);
V16 qotrt_tls_connect(V16 *, int);
V16 qotrt_tls_connect_h1(V16 *, int);
V16 qotrt_tls_last_error(V16 *, int);
V16 qotrt_tls_peer_subject(V16 *, int);
V16 qotrt_tls_pending(V16 *, int);
V16 qotrt_tls_upgrade(V16 *, int);
V16 qotrt_identity(V16 *, int);
V16 qotrt_to_array(V16 *, int);
V16 qotrt_to_bool(V16 *, int);
V16 qotrt_to_f32(V16 *, int);
V16 qotrt_to_f64(V16 *, int);
V16 qotrt_to_i32(V16 *, int);
V16 qotrt_to_i64(V16 *, int);
V16 qotrt_to_num(V16 *, int);
V16 qotrt_to_u32(V16 *, int);
V16 qotrt_to_u64(V16 *, int);
V16 qotrt_type(V16 *, int);
V16 qotrt_type_is(V16 *, int);
V16 qotrt_type_of(V16 *, int);
V16 qotrt_url_decode(V16 *, int);
V16 qotrt_url_encode(V16 *, int);
V16 qotrt_username(V16 *, int);
V16 qotrt_utf8_char_count(V16 *, int);
V16 qotrt_utf8_decode(V16 *, int);
V16 qotrt_utf8_encode(V16 *, int);
}  // extern "C"

static V16 qmb_output(V16* a, int argc) {
  qotrt_output(a, argc); return qotrt_null_v();
}

namespace {
struct MirBuiltinEntry { const char* name; V16 (*fn)(V16*, int); };
static const MirBuiltinEntry kMirBuiltins[] = {
    {"__for_keys", &qotrt_for_keys},
    {"__is_number", &qotrt_is_number},
    {"__iter_len", &qotrt_iter_len},
    {"__obj_new", &qotrt_obj_new},
    {"acos", &qotrt_acos},
    {"args_get", &qotrt_args_get},
    {"arr_clear", &qotrt_arr_clear},
    {"arr_concat", &qotrt_arr_concat},
    {"arr_contains", &qotrt_arr_contains},
    {"arr_copy", &qotrt_arr_copy},
    {"arr_count", &qotrt_arr_count},
    {"arr_eq", &qotrt_arr_eq},
    {"arr_filter", &qotrt_arr_filter},
    {"arr_flatten", &qotrt_arr_flatten},
    {"arr_from", &qotrt_arr_from},
    {"arr_get", &qotrt_arr_get},
    {"arr_index_of", &qotrt_arr_index_of},
    {"arr_insert", &qotrt_arr_insert},
    {"arr_join", &qotrt_arr_join},
    {"arr_len", &qotrt_arr_len},
    {"arr_map", &qotrt_arr_map},
    {"arr_max", &qotrt_arr_max},
    {"arr_min", &qotrt_arr_min},
    {"arr_new", &qotrt_bi_arr_new},
    {"arr_new_n", &qotrt_arr_new_n},
    {"arr_pop", &qotrt_arr_pop},
    {"arr_push", &qotrt_bi_arr_push},
    {"arr_reduce", &qotrt_arr_reduce},
    {"arr_remove", &qotrt_arr_remove},
    {"arr_remove_at", &qotrt_arr_remove_at},
    {"arr_reverse", &qotrt_arr_reverse},
    {"arr_set", &qotrt_arr_set},
    {"arr_slice", &qotrt_arr_slice},
    {"arr_sort", &qotrt_arr_sort},
    {"arr_sort_by", &qotrt_arr_sort_by},
    {"arr_sum", &qotrt_arr_sum},
    {"arr_unique", &qotrt_arr_unique},
    {"asin", &qotrt_asin},
    {"atan", &qotrt_atan},
    {"atan2", &qotrt_atan2},
    {"bit_and", &qotrt_bit_and},
    {"bit_not", &qotrt_bit_not},
    {"bit_or", &qotrt_bit_or},
    {"bit_shl", &qotrt_bit_shl},
    {"bit_shr", &qotrt_bit_shr},
    {"bit_xor", &qotrt_bit_xor},
    {"bytes_byte_at", &qotrt_bytes_byte_at},
    {"bytes_concat", &qotrt_bytes_concat},
    {"bytes_eq", &qotrt_bytes_eq},
    {"bytes_find", &qotrt_bytes_find},
    {"bytes_from_base64", &qotrt_bytes_from_base64},
    {"bytes_from_hex", &qotrt_bytes_from_hex},
    {"bytes_len", &qotrt_bytes_len},
    {"bytes_slice", &qotrt_bytes_slice},
    {"bytes_to_base64", &qotrt_bytes_to_base64},
    {"bytes_to_hex", &qotrt_bytes_to_hex},
    {"char_at", &qotrt_char_at},
    {"char_index_byte", &qotrt_char_index_byte},
    {"char_len", &qotrt_char_len},
    {"char_lower", &qotrt_char_lower},
    {"char_slice", &qotrt_char_slice},
    {"char_upper", &qotrt_char_upper},
    {"cinget", &qotrt_input},
    {"cos", &qotrt_cos},
    {"cwd", &qotrt_cwd},
    {"cwd_set", &qotrt_cwd_set},
    {"dict_clear", &qotrt_dict_clear},
    {"dict_copy", &qotrt_dict_copy},
    {"dict_del", &qotrt_dict_del},
    {"dict_from", &qotrt_dict_from},
    {"dict_get", &qotrt_dict_get},
    {"dict_get_or", &qotrt_dict_get_or},
    {"dict_get_path", &qotrt_dict_get_path},
    {"dict_has", &qotrt_dict_has},
    {"dict_invert", &qotrt_dict_invert},
    {"dict_items", &qotrt_dict_items},
    {"dict_keys", &qotrt_dict_keys},
    {"dict_len", &qotrt_dict_len},
    {"dict_merge", &qotrt_dict_merge},
    {"dict_new", &qotrt_bi_dict_new},
    {"dict_set", &qotrt_dict_set},
    {"dict_set_path", &qotrt_dict_set_path},
    {"dict_update", &qotrt_dict_update},
    {"dict_values", &qotrt_dict_values},
    {"dir_list", &qotrt_dir_list},
    {"dir_mkdir", &qotrt_dir_mkdir},
    {"dir_mkdirs", &qotrt_dir_mkdirs},
    {"dir_remove", &qotrt_dir_remove},
    {"dir_size", &qotrt_dir_size},
    {"env_expand", &qotrt_env_expand},
    {"env_get", &qotrt_env_get},
    {"env_list", &qotrt_env_list},
    {"env_set", &qotrt_env_set},
    {"env_unset", &qotrt_env_unset},
    {"err", &qotrt_err},
    {"err_val", &qotrt_err_val},
    {"exp", &qotrt_exp},
    {"ffi_abi_version", &qotrt_ffi_abi_version},
    {"ffi_call", &qotrt_ffi_call},
    {"ffi_call_v", &qotrt_ffi_call_v},
    {"ffi_free", &qotrt_ffi_free},
    {"ffi_last_error", &qotrt_ffi_last_error},
    {"ffi_load", &qotrt_ffi_load},
    {"ffi_ptr", &qotrt_ffi_ptr},
    {"ffi_str", &qotrt_ffi_str},
    {"ffi_sym", &qotrt_ffi_sym},
    {"file_close", &qotrt_file_close},
    {"file_copy", &qotrt_file_copy},
    {"file_exists", &qotrt_file_exists},
    {"file_flush", &qotrt_file_flush},
    {"file_lock", &qotrt_file_lock},
    {"file_mtime", &qotrt_file_mtime},
    {"file_open", &qotrt_file_open},
    {"file_read", &qotrt_file_read},
    {"file_read_all", &qotrt_file_read_all},
    {"file_remove", &qotrt_file_remove},
    {"file_rename", &qotrt_file_rename},
    {"file_seek", &qotrt_file_seek},
    {"file_size", &qotrt_file_size},
    {"file_stat", &qotrt_file_stat},
    {"file_sync", &qotrt_file_sync},
    {"file_tell", &qotrt_file_tell},
    {"file_truncate", &qotrt_file_truncate},
    {"file_write", &qotrt_file_write},
    {"file_write_at", &qotrt_file_write_at},
    {"glen", &qotrt_glen},
    {"gtypes", &qotrt_gtypes},
    {"h2_huffman", &qotrt_h2_huffman},
    {"handle_valid", &qotrt_handle_valid},
    {"hostname", &qotrt_hostname},
    {"hypot", &qotrt_hypot},
    {"input", &qotrt_input},
    {"int_div", &qotrt_int_div},
    {"int_floor_div", &qotrt_int_floor_div},
    {"int_mod", &qotrt_int_mod},
    {"int_to_str", &qotrt_int_to_str},
    {"is_array", &qotrt_is_array},
    {"is_bool", &qotrt_is_bool},
    {"is_dict", &qotrt_is_dict},
    {"is_err", &qotrt_bi_is_err},
    {"is_handle", &qotrt_is_handle},
    {"is_null", &qotrt_is_null},
    {"is_string", &qotrt_is_string},
    {"json_decode", &qotrt_json_decode},
    {"json_encode", &qotrt_json_encode},
    {"json_pretty", &qotrt_json_pretty},
    {"json_valid", &qotrt_json_valid},
    {"len", &qotrt_glen},
    {"log", &qotrt_log},
    {"log10", &qotrt_log10},
    {"log2", &qotrt_log2},
    {"num_abs", &qotrt_num_abs},
    {"num_ceil", &qotrt_num_ceil},
    {"num_clamp", &qotrt_num_clamp},
    {"num_e", &qotrt_num_e},
    {"num_eq", &qotrt_num_eq},
    {"num_floor", &qotrt_num_floor},
    {"num_is_inf", &qotrt_num_is_inf},
    {"num_is_nan", &qotrt_num_is_nan},
    {"num_is_valid", &qotrt_num_is_valid},
    {"num_max", &qotrt_num_max},
    {"num_min", &qotrt_num_min},
    {"num_pi", &qotrt_num_pi},
    {"num_round", &qotrt_num_round},
    {"num_sign", &qotrt_num_sign},
    {"num_to_str", &qotrt_num_to_str},
    {"num_to_str_int", &qotrt_num_to_str_int},
    {"num_trunc", &qotrt_num_trunc},
    {"numbers", &qotrt_numbers},
    {"output", &qmb_output},
    {"path_basename", &qotrt_path_basename},
    {"path_dirname", &qotrt_path_dirname},
    {"path_ext", &qotrt_path_ext},
    {"path_is_absolute", &qotrt_path_is_absolute},
    {"path_is_dir", &qotrt_path_is_dir},
    {"path_is_file", &qotrt_path_is_file},
    {"path_join", &qotrt_path_join},
    {"path_normalize", &qotrt_path_normalize},
    {"path_stem", &qotrt_path_stem},
    {"plugin_call", &qotrt_plugin_call},
    {"plugin_free", &qotrt_plugin_free},
    {"plugin_load", &qotrt_plugin_load},
    {"plugin_names", &qotrt_plugin_names},
    {"proc_exit_code", &qotrt_proc_exit_code},
    {"proc_is_running", &qotrt_proc_is_running},
    {"proc_kill", &qotrt_proc_kill},
    {"proc_pid", &qotrt_proc_pid},
    {"proc_run", &qotrt_proc_run},
    {"proc_shell", &qotrt_proc_shell},
    {"proc_spawn", &qotrt_proc_spawn},
    {"proc_wait", &qotrt_proc_wait},
    {"push", &qotrt_push},
    {"rand_int", &qotrt_rand_int},
    {"rand_range", &qotrt_rand_range},
    {"rand_seed", &qotrt_rand_seed},
    {"sin", &qotrt_sin},
    {"socket_accept", &qotrt_socket_accept},
    {"socket_bind", &qotrt_socket_bind},
    {"socket_close", &qotrt_socket_close},
    {"socket_connect", &qotrt_socket_connect},
    {"socket_listen", &qotrt_socket_listen},
    {"socket_local_addr", &qotrt_socket_local_addr},
    {"socket_new", &qotrt_socket_new},
    {"socket_recv", &qotrt_socket_recv},
    {"socket_recv_line", &qotrt_socket_recv_line},
    {"socket_remote_addr", &qotrt_socket_remote_addr},
    {"socket_resolve", &qotrt_socket_resolve},
    {"socket_select", &qotrt_socket_select},
    {"socket_send", &qotrt_socket_send},
    {"socket_send_all", &qotrt_socket_send_all},
    {"socket_set_nodelay", &qotrt_socket_set_nodelay},
    {"socket_set_timeout", &qotrt_socket_set_timeout},
    {"socket_udp_new", &qotrt_socket_udp_new},
    {"socket_udp_recv", &qotrt_socket_udp_recv},
    {"socket_udp_send", &qotrt_socket_udp_send},
    {"stderr_write", &qotrt_stderr_write},
    {"stdin_read_line", &qotrt_stdin_read_line},
    {"stdout_write", &qotrt_stdout_write},
    {"str", &qotrt_strings},
    {"str_byte_at", &qotrt_str_byte_at},
    {"str_cmp", &qotrt_str_cmp},
    {"str_contains", &qotrt_str_contains},
    {"str_count", &qotrt_str_count},
    {"str_empty", &qotrt_str_empty},
    {"str_ends_with", &qotrt_str_ends_with},
    {"str_eq_ignore_case", &qotrt_str_eq_ignore_case},
    {"str_find", &qotrt_str_find},
    {"str_format", &qotrt_str_format},
    {"str_hash", &qotrt_str_hash},
    {"str_index_of_any", &qotrt_str_index_of_any},
    {"str_join", &qotrt_str_join},
    {"str_len", &qotrt_str_len},
    {"str_lower", &qotrt_str_lower},
    {"str_ltrim", &qotrt_str_ltrim},
    {"str_pad_left", &qotrt_str_pad_left},
    {"str_pad_right", &qotrt_str_pad_right},
    {"str_repeat", &qotrt_str_repeat},
    {"str_replace", &qotrt_str_replace},
    {"str_replace_n", &qotrt_str_replace_n},
    {"str_reverse", &qotrt_str_reverse},
    {"str_rfind", &qotrt_str_rfind},
    {"str_rtrim", &qotrt_str_rtrim},
    {"str_slice", &qotrt_str_slice},
    {"str_split", &qotrt_str_split},
    {"str_split_lines", &qotrt_str_split_lines},
    {"str_split_n", &qotrt_str_split_n},
    {"str_starts_with", &qotrt_str_starts_with},
    {"str_starts_with_any", &qotrt_str_starts_with_any},
    {"str_to_int", &qotrt_str_to_int},
    {"str_to_num", &qotrt_str_to_num},
    {"str_trim", &qotrt_str_trim},
    {"str_upper", &qotrt_str_upper},
    {"str_utf8_valid", &qotrt_str_utf8_valid},
    {"strings", &qotrt_strings},
    {"tan", &qotrt_tan},
    {"time_date_parts", &qotrt_time_date_parts},
    {"time_make", &qotrt_time_make},
    {"time_monotonic", &qotrt_time_monotonic},
    {"time_monotonic_ms", &qotrt_time_monotonic_ms},
    {"time_monotonic_us", &qotrt_time_monotonic_us},
    {"time_now", &qotrt_time_now},
    {"time_now_ms", &qotrt_time_now_ms},
    {"time_now_us", &qotrt_time_now_us},
    {"time_parse", &qotrt_time_parse},
    {"time_sleep_ms", &qotrt_time_sleep_ms},
    {"time_strftime", &qotrt_time_strftime},
    {"time_utc_parts", &qotrt_time_utc_parts},
    {"time_zone_offset", &qotrt_time_zone_offset},
    {"tls_alpn", &qotrt_tls_alpn},
    {"tls_cipher", &qotrt_tls_cipher},
    {"tls_connect", &qotrt_tls_connect},
    {"tls_connect_h1", &qotrt_tls_connect_h1},
    {"tls_last_error", &qotrt_tls_last_error},
    {"tls_peer_subject", &qotrt_tls_peer_subject},
    {"tls_pending", &qotrt_tls_pending},
    {"tls_upgrade", &qotrt_tls_upgrade},
    {"to_any", &qotrt_identity},
    {"to_array", &qotrt_to_array},
    {"to_bool", &qotrt_to_bool},
    {"to_f32", &qotrt_to_f32},
    {"to_f64", &qotrt_to_f64},
    {"to_i32", &qotrt_to_i32},
    {"to_i64", &qotrt_to_i64},
    {"to_num", &qotrt_to_num},
    {"to_u32", &qotrt_to_u32},
    {"to_u64", &qotrt_to_u64},
    {"type", &qotrt_type},
    {"type_is", &qotrt_type_is},
    {"type_of", &qotrt_type_of},
    {"url_decode", &qotrt_url_decode},
    {"url_encode", &qotrt_url_encode},
    {"username", &qotrt_username},
    {"utf8_char_count", &qotrt_utf8_char_count},
    {"utf8_decode", &qotrt_utf8_decode},
    {"utf8_encode", &qotrt_utf8_encode},
};
static const size_t kMirBuiltinCount = sizeof(kMirBuiltins) / sizeof(kMirBuiltins[0]);

static char g_mir_bi_last_name[64] = "";
static int g_mir_bi_last_idx = -1;
static int mir_builtin_lower(const char* name) {
    if (g_mir_bi_last_name[0] && std::strcmp(name, g_mir_bi_last_name) == 0)
        return g_mir_bi_last_idx;
    size_t lo = 0, hi = kMirBuiltinCount;
    int found = -1;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = std::strcmp(name, kMirBuiltins[mid].name);
        if (c == 0) { found = static_cast<int>(mid); break; }
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    std::strncpy(g_mir_bi_last_name, name, sizeof(g_mir_bi_last_name) - 1);
    g_mir_bi_last_name[sizeof(g_mir_bi_last_name) - 1] = 0;
    g_mir_bi_last_idx = found;
    return found;
}
}  // namespace

extern "C" {
int qotmir_builtin_id(const char* name) {
    return name ? mir_builtin_lower(name) : -1;
}
int qotmir_builtin_exists(const char* name) {
    return name && mir_builtin_lower(name) >= 0 ? 1 : 0;
}
int qotmir_builtin_raw_by_id(int idx, void* out, const void* args, int argc) {
    if (idx < 0 || static_cast<size_t>(idx) >= kMirBuiltinCount) return 0;
    V16* a = const_cast<V16*>(reinterpret_cast<const V16*>(args));
    if (out) *reinterpret_cast<V16*>(out) = kMirBuiltins[idx].fn(a, argc);
    else (void)kMirBuiltins[idx].fn(a, argc);
    return 1;
}
int qotmir_builtin_raw(const char* name, void* out, const void* args, int argc) {
    if (!name) return 0;
    return qotmir_builtin_raw_by_id(mir_builtin_lower(name), out, args, argc);
}
}  // extern "C"
