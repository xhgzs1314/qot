// 由 qotc/tools/gen_interp_dispatch.py 从 builtins_gen.cpp 生成 —— 请勿手改。
// S4 直译器的内建分派表：名字 → qotrt_*（语义单一真相源 = runtime）。
#include "qotc/interp.h"

extern "C" V16 qotrt_vg_animate(V16 *, int);
extern "C" V16 qotrt_vg_animate_stop(V16 *, int);
extern "C" V16 qotrt_vg_apply_tpl(V16 *, int);
extern "C" V16 qotrt_vg_backend(V16 *, int);
extern "C" V16 qotrt_vg_bind(V16 *, int);
extern "C" V16 qotrt_vg_brush_bitmap(V16 *, int);
extern "C" V16 qotrt_vg_brush_extend(V16 *, int);
extern "C" V16 qotrt_vg_brush_free(V16 *, int);
extern "C" V16 qotrt_vg_brush_linear(V16 *, int);
extern "C" V16 qotrt_vg_brush_radial(V16 *, int);
extern "C" V16 qotrt_vg_brush_radial_focus(V16 *, int);
extern "C" V16 qotrt_vg_brush_solid(V16 *, int);
extern "C" V16 qotrt_vg_brush_transform(V16 *, int);
extern "C" V16 qotrt_vg_button_set_border_radius(V16 *, int);
extern "C" V16 qotrt_vg_button_set_color(V16 *, int);
extern "C" V16 qotrt_vg_button_set_font_size(V16 *, int);
extern "C" V16 qotrt_vg_button_set_hover_color(V16 *, int);
extern "C" V16 qotrt_vg_button_set_text(V16 *, int);
extern "C" V16 qotrt_vg_button_set_text_color(V16 *, int);
extern "C" V16 qotrt_vg_canvas_on_draw(V16 *, int);
extern "C" V16 qotrt_vg_card_set_bg_color(V16 *, int);
extern "C" V16 qotrt_vg_card_set_border_radius(V16 *, int);
extern "C" V16 qotrt_vg_card_set_elevation(V16 *, int);
extern "C" V16 qotrt_vg_card_set_title(V16 *, int);
extern "C" V16 qotrt_vg_checkbox_get_checked(V16 *, int);
extern "C" V16 qotrt_vg_checkbox_set_checked(V16 *, int);
extern "C" V16 qotrt_vg_clear_tpl(V16 *, int);
extern "C" V16 qotrt_vg_clipboard_get(V16 *, int);
extern "C" V16 qotrt_vg_clipboard_set(V16 *, int);
extern "C" V16 qotrt_vg_close_window(V16 *, int);
extern "C" V16 qotrt_vg_colorpicker_get_rgb(V16 *, int);
extern "C" V16 qotrt_vg_colorpicker_set_rgb(V16 *, int);
extern "C" V16 qotrt_vg_combobox_add_item(V16 *, int);
extern "C" V16 qotrt_vg_combobox_clear(V16 *, int);
extern "C" V16 qotrt_vg_combobox_get_selected(V16 *, int);
extern "C" V16 qotrt_vg_combobox_set_selected(V16 *, int);
extern "C" V16 qotrt_vg_create_button(V16 *, int);
extern "C" V16 qotrt_vg_create_canvas(V16 *, int);
extern "C" V16 qotrt_vg_create_card(V16 *, int);
extern "C" V16 qotrt_vg_create_checkbox(V16 *, int);
extern "C" V16 qotrt_vg_create_colorpicker(V16 *, int);
extern "C" V16 qotrt_vg_create_combobox(V16 *, int);
extern "C" V16 qotrt_vg_create_datepicker(V16 *, int);
extern "C" V16 qotrt_vg_create_image(V16 *, int);
extern "C" V16 qotrt_vg_create_label(V16 *, int);
extern "C" V16 qotrt_vg_create_listbox(V16 *, int);
extern "C" V16 qotrt_vg_create_menu(V16 *, int);
extern "C" V16 qotrt_vg_create_progressbar(V16 *, int);
extern "C" V16 qotrt_vg_create_scrollpane(V16 *, int);
extern "C" V16 qotrt_vg_create_slider(V16 *, int);
extern "C" V16 qotrt_vg_create_spinner(V16 *, int);
extern "C" V16 qotrt_vg_create_tabcontrol(V16 *, int);
extern "C" V16 qotrt_vg_create_table(V16 *, int);
extern "C" V16 qotrt_vg_create_textbox(V16 *, int);
extern "C" V16 qotrt_vg_create_toggle(V16 *, int);
extern "C" V16 qotrt_vg_create_vlist(V16 *, int);
extern "C" V16 qotrt_vg_create_window(V16 *, int);
extern "C" V16 qotrt_vg_datepicker_get_date(V16 *, int);
extern "C" V16 qotrt_vg_datepicker_set_date(V16 *, int);
extern "C" V16 qotrt_vg_destroy(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_ellipse(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_ellipse_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_rect(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_rect_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_round_rect(V16 *, int);
extern "C" V16 qotrt_vg_draw_fill_round_rect_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_gradient_rect(V16 *, int);
extern "C" V16 qotrt_vg_draw_image(V16 *, int);
extern "C" V16 qotrt_vg_draw_image_ex(V16 *, int);
extern "C" V16 qotrt_vg_draw_image_round(V16 *, int);
extern "C" V16 qotrt_vg_draw_line(V16 *, int);
extern "C" V16 qotrt_vg_draw_measure_text(V16 *, int);
extern "C" V16 qotrt_vg_draw_measure_text_ex(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_blend(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_blur(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_clip(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_mask(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_shadow(V16 *, int);
extern "C" V16 qotrt_vg_draw_pop_transform(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_blend(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_blur(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_clip(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_clip_path(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_mask(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_rotate(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_scale(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_shadow(V16 *, int);
extern "C" V16 qotrt_vg_draw_push_translate(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_ellipse(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_ellipse_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_rect(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_rect_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_round_rect(V16 *, int);
extern "C" V16 qotrt_vg_draw_stroke_round_rect_brush(V16 *, int);
extern "C" V16 qotrt_vg_draw_text(V16 *, int);
extern "C" V16 qotrt_vg_draw_text_ex(V16 *, int);
extern "C" V16 qotrt_vg_easing(V16 *, int);
extern "C" V16 qotrt_vg_geo_hit(V16 *, int);
extern "C" V16 qotrt_vg_get_pos(V16 *, int);
extern "C" V16 qotrt_vg_get_size(V16 *, int);
extern "C" V16 qotrt_vg_image_free(V16 *, int);
extern "C" V16 qotrt_vg_image_load(V16 *, int);
extern "C" V16 qotrt_vg_image_size(V16 *, int);
extern "C" V16 qotrt_vg_init(V16 *, int);
extern "C" V16 qotrt_vg_label_set_font_size(V16 *, int);
extern "C" V16 qotrt_vg_label_set_text(V16 *, int);
extern "C" V16 qotrt_vg_label_set_text_color(V16 *, int);
extern "C" V16 qotrt_vg_last_error(V16 *, int);
extern "C" V16 qotrt_vg_layout_add(V16 *, int);
extern "C" V16 qotrt_vg_layout_begin(V16 *, int);
extern "C" V16 qotrt_vg_layout_cols(V16 *, int);
extern "C" V16 qotrt_vg_layout_end(V16 *, int);
extern "C" V16 qotrt_vg_layout_padding(V16 *, int);
extern "C" V16 qotrt_vg_layout_props(V16 *, int);
extern "C" V16 qotrt_vg_layout_spacing(V16 *, int);
extern "C" V16 qotrt_vg_list_add_item(V16 *, int);
extern "C" V16 qotrt_vg_list_draw_count(V16 *, int);
extern "C" V16 qotrt_vg_list_on_data(V16 *, int);
extern "C" V16 qotrt_vg_list_set_count(V16 *, int);
extern "C" V16 qotrt_vg_listbox_add_item(V16 *, int);
extern "C" V16 qotrt_vg_listbox_clear(V16 *, int);
extern "C" V16 qotrt_vg_listbox_get_selected(V16 *, int);
extern "C" V16 qotrt_vg_listbox_set_selected(V16 *, int);
extern "C" V16 qotrt_vg_menu_add_item(V16 *, int);
extern "C" V16 qotrt_vg_menu_bg(V16 *, int);
extern "C" V16 qotrt_vg_menu_border(V16 *, int);
extern "C" V16 qotrt_vg_menu_destroy(V16 *, int);
extern "C" V16 qotrt_vg_menu_hover_bg(V16 *, int);
extern "C" V16 qotrt_vg_menu_popup(V16 *, int);
extern "C" V16 qotrt_vg_menu_separator(V16 *, int);
extern "C" V16 qotrt_vg_menu_text_color(V16 *, int);
extern "C" V16 qotrt_vg_off_frame(V16 *, int);
extern "C" V16 qotrt_vg_on_change(V16 *, int);
extern "C" V16 qotrt_vg_on_click(V16 *, int);
extern "C" V16 qotrt_vg_on_close(V16 *, int);
extern "C" V16 qotrt_vg_on_drop(V16 *, int);
extern "C" V16 qotrt_vg_on_frame(V16 *, int);
extern "C" V16 qotrt_vg_on_key(V16 *, int);
extern "C" V16 qotrt_vg_on_load(V16 *, int);
extern "C" V16 qotrt_vg_on_menu(V16 *, int);
extern "C" V16 qotrt_vg_on_mouse(V16 *, int);
extern "C" V16 qotrt_vg_on_paint(V16 *, int);
extern "C" V16 qotrt_vg_on_resize(V16 *, int);
extern "C" V16 qotrt_vg_on_scroll(V16 *, int);
extern "C" V16 qotrt_vg_on_select(V16 *, int);
extern "C" V16 qotrt_vg_on_text(V16 *, int);
extern "C" V16 qotrt_vg_path_arc(V16 *, int);
extern "C" V16 qotrt_vg_path_begin(V16 *, int);
extern "C" V16 qotrt_vg_path_bounds(V16 *, int);
extern "C" V16 qotrt_vg_path_close(V16 *, int);
extern "C" V16 qotrt_vg_path_curve_to(V16 *, int);
extern "C" V16 qotrt_vg_path_dash(V16 *, int);
extern "C" V16 qotrt_vg_path_ellipse(V16 *, int);
extern "C" V16 qotrt_vg_path_fill(V16 *, int);
extern "C" V16 qotrt_vg_path_fill_brush(V16 *, int);
extern "C" V16 qotrt_vg_path_free(V16 *, int);
extern "C" V16 qotrt_vg_path_hit(V16 *, int);
extern "C" V16 qotrt_vg_path_line_cap(V16 *, int);
extern "C" V16 qotrt_vg_path_line_join(V16 *, int);
extern "C" V16 qotrt_vg_path_line_to(V16 *, int);
extern "C" V16 qotrt_vg_path_miter_limit(V16 *, int);
extern "C" V16 qotrt_vg_path_move_to(V16 *, int);
extern "C" V16 qotrt_vg_path_quad_to(V16 *, int);
extern "C" V16 qotrt_vg_path_rect(V16 *, int);
extern "C" V16 qotrt_vg_path_round_rect(V16 *, int);
extern "C" V16 qotrt_vg_path_store(V16 *, int);
extern "C" V16 qotrt_vg_path_stroke(V16 *, int);
extern "C" V16 qotrt_vg_path_stroke_brush(V16 *, int);
extern "C" V16 qotrt_vg_path_stroke_hit(V16 *, int);
extern "C" V16 qotrt_vg_path_svg_arc(V16 *, int);
extern "C" V16 qotrt_vg_poll_event(V16 *, int);
extern "C" V16 qotrt_vg_prevent_close(V16 *, int);
extern "C" V16 qotrt_vg_progressbar_get_value(V16 *, int);
extern "C" V16 qotrt_vg_progressbar_set_border_radius(V16 *, int);
extern "C" V16 qotrt_vg_progressbar_set_color(V16 *, int);
extern "C" V16 qotrt_vg_progressbar_set_value(V16 *, int);
extern "C" V16 qotrt_vg_request_frame(V16 *, int);
extern "C" V16 qotrt_vg_rich_add(V16 *, int);
extern "C" V16 qotrt_vg_rich_add_brush(V16 *, int);
extern "C" V16 qotrt_vg_rich_add_weight(V16 *, int);
extern "C" V16 qotrt_vg_rich_begin(V16 *, int);
extern "C" V16 qotrt_vg_rich_draw(V16 *, int);
extern "C" V16 qotrt_vg_rich_line_height(V16 *, int);
extern "C" V16 qotrt_vg_rich_measure(V16 *, int);
extern "C" V16 qotrt_vg_rich_spacing(V16 *, int);
extern "C" V16 qotrt_vg_run(V16 *, int);
extern "C" V16 qotrt_vg_scroll_attach(V16 *, int);
extern "C" V16 qotrt_vg_scroll_content(V16 *, int);
extern "C" V16 qotrt_vg_scroll_offset(V16 *, int);
extern "C" V16 qotrt_vg_scroll_style(V16 *, int);
extern "C" V16 qotrt_vg_scroll_to(V16 *, int);
extern "C" V16 qotrt_vg_set_dialog_result(V16 *, int);
extern "C" V16 qotrt_vg_set_enabled(V16 *, int);
extern "C" V16 qotrt_vg_set_font(V16 *, int);
extern "C" V16 qotrt_vg_set_opacity(V16 *, int);
extern "C" V16 qotrt_vg_set_position(V16 *, int);
extern "C" V16 qotrt_vg_set_size(V16 *, int);
extern "C" V16 qotrt_vg_set_theme(V16 *, int);
extern "C" V16 qotrt_vg_set_visible(V16 *, int);
extern "C" V16 qotrt_vg_set_window_bg_gradient(V16 *, int);
extern "C" V16 qotrt_vg_set_window_bg_rgba(V16 *, int);
extern "C" V16 qotrt_vg_set_window_borderless(V16 *, int);
extern "C" V16 qotrt_vg_set_window_round(V16 *, int);
extern "C" V16 qotrt_vg_set_window_size(V16 *, int);
extern "C" V16 qotrt_vg_set_window_title(V16 *, int);
extern "C" V16 qotrt_vg_set_window_topmost(V16 *, int);
extern "C" V16 qotrt_vg_show_dialog(V16 *, int);
extern "C" V16 qotrt_vg_show_window(V16 *, int);
extern "C" V16 qotrt_vg_slider_get_value(V16 *, int);
extern "C" V16 qotrt_vg_slider_set_fill_color(V16 *, int);
extern "C" V16 qotrt_vg_slider_set_value(V16 *, int);
extern "C" V16 qotrt_vg_spinner_start(V16 *, int);
extern "C" V16 qotrt_vg_spinner_stop(V16 *, int);
extern "C" V16 qotrt_vg_style_bg(V16 *, int);
extern "C" V16 qotrt_vg_style_bg_gradient(V16 *, int);
extern "C" V16 qotrt_vg_style_border(V16 *, int);
extern "C" V16 qotrt_vg_style_flags(V16 *, int);
extern "C" V16 qotrt_vg_style_padding(V16 *, int);
extern "C" V16 qotrt_vg_style_radius(V16 *, int);
extern "C" V16 qotrt_vg_style_reset(V16 *, int);
extern "C" V16 qotrt_vg_style_state_bg(V16 *, int);
extern "C" V16 qotrt_vg_style_state_text(V16 *, int);
extern "C" V16 qotrt_vg_style_text(V16 *, int);
extern "C" V16 qotrt_vg_surface(V16 *, int);
extern "C" V16 qotrt_vg_surface_begin(V16 *, int);
extern "C" V16 qotrt_vg_surface_draw(V16 *, int);
extern "C" V16 qotrt_vg_surface_end(V16 *, int);
extern "C" V16 qotrt_vg_surface_free(V16 *, int);
extern "C" V16 qotrt_vg_surface_pixel(V16 *, int);
extern "C" V16 qotrt_vg_tabcontrol_add_tab(V16 *, int);
extern "C" V16 qotrt_vg_tabcontrol_set_selected(V16 *, int);
extern "C" V16 qotrt_vg_table_add_column(V16 *, int);
extern "C" V16 qotrt_vg_table_add_row(V16 *, int);
extern "C" V16 qotrt_vg_table_get_selected(V16 *, int);
extern "C" V16 qotrt_vg_table_set_cell(V16 *, int);
extern "C" V16 qotrt_vg_table_set_selected(V16 *, int);
extern "C" V16 qotrt_vg_take_drop_file(V16 *, int);
extern "C" V16 qotrt_vg_taskbar_progress(V16 *, int);
extern "C" V16 qotrt_vg_taskbar_state(V16 *, int);
extern "C" V16 qotrt_vg_textbox_get_text(V16 *, int);
extern "C" V16 qotrt_vg_textbox_set_font_size(V16 *, int);
extern "C" V16 qotrt_vg_textbox_set_placeholder(V16 *, int);
extern "C" V16 qotrt_vg_textbox_set_text(V16 *, int);
extern "C" V16 qotrt_vg_textbox_set_text_color(V16 *, int);
extern "C" V16 qotrt_vg_textstyle(V16 *, int);
extern "C" V16 qotrt_vg_textstyle_free(V16 *, int);
extern "C" V16 qotrt_vg_toast(V16 *, int);
extern "C" V16 qotrt_vg_toast_style(V16 *, int);
extern "C" V16 qotrt_vg_toggle_get_checked(V16 *, int);
extern "C" V16 qotrt_vg_toggle_set_checked(V16 *, int);
extern "C" V16 qotrt_vg_tpl_create(V16 *, int);
extern "C" V16 qotrt_vg_tpl_default(V16 *, int);
extern "C" V16 qotrt_vg_tpl_free(V16 *, int);
extern "C" V16 qotrt_vg_tpl_part(V16 *, int);
extern "C" V16 qotrt_vg_tpl_part_dyn(V16 *, int);
extern "C" V16 qotrt_vg_tpl_part_text(V16 *, int);
extern "C" V16 qotrt_vg_tpl_state(V16 *, int);
extern "C" V16 qotrt_vg_tpl_transition(V16 *, int);
extern "C" V16 qotrt_vg_unbind(V16 *, int);
extern "C" V16 qotrt_vg_uninit(V16 *, int);
extern "C" V16 qotrt_vg_wait_event(V16 *, int);
extern "C" V16 qotrt_vg_window_accept_files(V16 *, int);
extern "C" V16 qotrt_vg_window_backdrop(V16 *, int);
extern "C" V16 qotrt_vg_window_client_size(V16 *, int);
extern "C" V16 qotrt_vg_window_drag(V16 *, int);
extern "C" V16 qotrt_vg_window_maximize(V16 *, int);
extern "C" V16 qotrt_vg_window_minimize(V16 *, int);
extern "C" V16 qotrt_vg_window_restore(V16 *, int);
extern "C" V16 qotrt_vg_window_transparent(V16 *, int);

namespace qotc {

static V16 bi_args_get(V16 *a, int argc) {
  return s4ArgsGet();
}

static V16 bi_output(V16 *a, int argc) {
  qotrt_output1(&a[0]); return qotrt_null_v();
}

const BuiltinEntry kBuiltinDispatch[] = {
  { "__for_keys", &qotrt_for_keys },
  { "__is_number", &qotrt_is_number },
  { "__iter_len", &qotrt_iter_len },
  { "__obj_new", &qotrt_obj_new },
  { "acos", &qotrt_acos },
  { "args_get", &bi_args_get },
  { "arr_clear", &qotrt_arr_clear },
  { "arr_concat", &qotrt_arr_concat },
  { "arr_contains", &qotrt_arr_contains },
  { "arr_copy", &qotrt_arr_copy },
  { "arr_count", &qotrt_arr_count },
  { "arr_eq", &qotrt_arr_eq },
  { "arr_filter", &qotrt_arr_filter },
  { "arr_flatten", &qotrt_arr_flatten },
  { "arr_from", &qotrt_arr_from },
  { "arr_get", &qotrt_arr_get },
  { "arr_index_of", &qotrt_arr_index_of },
  { "arr_insert", &qotrt_arr_insert },
  { "arr_join", &qotrt_arr_join },
  { "arr_len", &qotrt_arr_len },
  { "arr_map", &qotrt_arr_map },
  { "arr_max", &qotrt_arr_max },
  { "arr_min", &qotrt_arr_min },
  { "arr_new", &qotrt_bi_arr_new },
  { "arr_new_n", &qotrt_arr_new_n },
  { "arr_pop", &qotrt_arr_pop },
  { "arr_push", &qotrt_bi_arr_push },
  { "arr_reduce", &qotrt_arr_reduce },
  { "arr_remove", &qotrt_arr_remove },
  { "arr_remove_at", &qotrt_arr_remove_at },
  { "arr_reverse", &qotrt_arr_reverse },
  { "arr_set", &qotrt_arr_set },
  { "arr_slice", &qotrt_arr_slice },
  { "arr_sort", &qotrt_arr_sort },
  { "arr_sort_by", &qotrt_arr_sort_by },
  { "arr_sum", &qotrt_arr_sum },
  { "arr_unique", &qotrt_arr_unique },
  { "asin", &qotrt_asin },
  { "atan", &qotrt_atan },
  { "atan2", &qotrt_atan2 },
  { "bit_and", &qotrt_bit_and },
  { "bit_not", &qotrt_bit_not },
  { "bit_or", &qotrt_bit_or },
  { "bit_shl", &qotrt_bit_shl },
  { "bit_shr", &qotrt_bit_shr },
  { "bit_xor", &qotrt_bit_xor },
  { "bytes_byte_at", &qotrt_bytes_byte_at },
  { "bytes_concat", &qotrt_bytes_concat },
  { "bytes_eq", &qotrt_bytes_eq },
  { "bytes_find", &qotrt_bytes_find },
  { "bytes_from_base64", &qotrt_bytes_from_base64 },
  { "bytes_from_hex", &qotrt_bytes_from_hex },
  { "bytes_len", &qotrt_bytes_len },
  { "bytes_slice", &qotrt_bytes_slice },
  { "bytes_to_base64", &qotrt_bytes_to_base64 },
  { "bytes_to_hex", &qotrt_bytes_to_hex },
  { "char_at", &qotrt_char_at },
  { "char_index_byte", &qotrt_char_index_byte },
  { "char_len", &qotrt_char_len },
  { "char_lower", &qotrt_char_lower },
  { "char_slice", &qotrt_char_slice },
  { "char_upper", &qotrt_char_upper },
  { "cinget", &qotrt_input },
  { "cos", &qotrt_cos },
  { "cwd", &qotrt_cwd },
  { "cwd_set", &qotrt_cwd_set },
  { "dict_clear", &qotrt_dict_clear },
  { "dict_copy", &qotrt_dict_copy },
  { "dict_del", &qotrt_dict_del },
  { "dict_from", &qotrt_dict_from },
  { "dict_get", &qotrt_dict_get },
  { "dict_get_or", &qotrt_dict_get_or },
  { "dict_get_path", &qotrt_dict_get_path },
  { "dict_has", &qotrt_dict_has },
  { "dict_invert", &qotrt_dict_invert },
  { "dict_items", &qotrt_dict_items },
  { "dict_keys", &qotrt_dict_keys },
  { "dict_len", &qotrt_dict_len },
  { "dict_merge", &qotrt_dict_merge },
  { "dict_new", &qotrt_bi_dict_new },
  { "dict_set", &qotrt_dict_set },
  { "dict_set_path", &qotrt_dict_set_path },
  { "dict_update", &qotrt_dict_update },
  { "dict_values", &qotrt_dict_values },
  { "dir_list", &qotrt_dir_list },
  { "dir_mkdir", &qotrt_dir_mkdir },
  { "dir_mkdirs", &qotrt_dir_mkdirs },
  { "dir_remove", &qotrt_dir_remove },
  { "dir_size", &qotrt_dir_size },
  { "env_expand", &qotrt_env_expand },
  { "env_get", &qotrt_env_get },
  { "env_list", &qotrt_env_list },
  { "env_set", &qotrt_env_set },
  { "env_unset", &qotrt_env_unset },
  { "err", &qotrt_err },
  { "err_val", &qotrt_err_val },
  { "exp", &qotrt_exp },
  { "ffi_abi_version", &qotrt_ffi_abi_version },
  { "ffi_call", &qotrt_ffi_call },
  { "ffi_call_v", &qotrt_ffi_call_v },
  { "ffi_free", &qotrt_ffi_free },
  { "ffi_last_error", &qotrt_ffi_last_error },
  { "ffi_load", &qotrt_ffi_load },
  { "ffi_ptr", &qotrt_ffi_ptr },
  { "ffi_str", &qotrt_ffi_str },
  { "ffi_sym", &qotrt_ffi_sym },
  { "file_close", &qotrt_file_close },
  { "file_copy", &qotrt_file_copy },
  { "file_exists", &qotrt_file_exists },
  { "file_flush", &qotrt_file_flush },
  { "file_lock", &qotrt_file_lock },
  { "file_mtime", &qotrt_file_mtime },
  { "file_open", &qotrt_file_open },
  { "file_read", &qotrt_file_read },
  { "file_read_all", &qotrt_file_read_all },
  { "file_remove", &qotrt_file_remove },
  { "file_rename", &qotrt_file_rename },
  { "file_seek", &qotrt_file_seek },
  { "file_size", &qotrt_file_size },
  { "file_stat", &qotrt_file_stat },
  { "file_sync", &qotrt_file_sync },
  { "file_tell", &qotrt_file_tell },
  { "file_truncate", &qotrt_file_truncate },
  { "file_write", &qotrt_file_write },
  { "file_write_at", &qotrt_file_write_at },
  { "glen", &qotrt_glen },
  { "gtypes", &qotrt_gtypes },
  { "h2_huffman", &qotrt_h2_huffman },
  { "handle_valid", &qotrt_handle_valid },
  { "hostname", &qotrt_hostname },
  { "hypot", &qotrt_hypot },
  { "input", &qotrt_input },
  { "int_div", &qotrt_int_div },
  { "int_floor_div", &qotrt_int_floor_div },
  { "int_mod", &qotrt_int_mod },
  { "int_to_str", &qotrt_int_to_str },
  { "is_array", &qotrt_is_array },
  { "is_bool", &qotrt_is_bool },
  { "is_dict", &qotrt_is_dict },
  { "is_err", &qotrt_bi_is_err },
  { "is_handle", &qotrt_is_handle },
  { "is_null", &qotrt_is_null },
  { "is_string", &qotrt_is_string },
  { "json_decode", &qotrt_json_decode },
  { "json_encode", &qotrt_json_encode },
  { "json_pretty", &qotrt_json_pretty },
  { "json_valid", &qotrt_json_valid },
  { "len", &qotrt_glen },
  { "log", &qotrt_log },
  { "log10", &qotrt_log10 },
  { "log2", &qotrt_log2 },
  { "num_abs", &qotrt_num_abs },
  { "num_ceil", &qotrt_num_ceil },
  { "num_clamp", &qotrt_num_clamp },
  { "num_e", &qotrt_num_e },
  { "num_eq", &qotrt_num_eq },
  { "num_floor", &qotrt_num_floor },
  { "num_is_inf", &qotrt_num_is_inf },
  { "num_is_nan", &qotrt_num_is_nan },
  { "num_is_valid", &qotrt_num_is_valid },
  { "num_max", &qotrt_num_max },
  { "num_min", &qotrt_num_min },
  { "num_pi", &qotrt_num_pi },
  { "num_round", &qotrt_num_round },
  { "num_sign", &qotrt_num_sign },
  { "num_to_str", &qotrt_num_to_str },
  { "num_to_str_int", &qotrt_num_to_str_int },
  { "num_trunc", &qotrt_num_trunc },
  { "numbers", &qotrt_numbers },
  { "output", &bi_output },
  { "path_basename", &qotrt_path_basename },
  { "path_dirname", &qotrt_path_dirname },
  { "path_ext", &qotrt_path_ext },
  { "path_is_absolute", &qotrt_path_is_absolute },
  { "path_is_dir", &qotrt_path_is_dir },
  { "path_is_file", &qotrt_path_is_file },
  { "path_join", &qotrt_path_join },
  { "path_normalize", &qotrt_path_normalize },
  { "path_stem", &qotrt_path_stem },
  { "plugin_call", &qotrt_plugin_call },
  { "plugin_free", &qotrt_plugin_free },
  { "plugin_load", &qotrt_plugin_load },
  { "plugin_names", &qotrt_plugin_names },
  { "proc_exit_code", &qotrt_proc_exit_code },
  { "proc_is_running", &qotrt_proc_is_running },
  { "proc_kill", &qotrt_proc_kill },
  { "proc_pid", &qotrt_proc_pid },
  { "proc_run", &qotrt_proc_run },
  { "proc_shell", &qotrt_proc_shell },
  { "proc_spawn", &qotrt_proc_spawn },
  { "proc_wait", &qotrt_proc_wait },
  { "push", &qotrt_push },
  { "rand_int", &qotrt_rand_int },
  { "rand_range", &qotrt_rand_range },
  { "rand_seed", &qotrt_rand_seed },
  { "sin", &qotrt_sin },
  { "socket_accept", &qotrt_socket_accept },
  { "socket_bind", &qotrt_socket_bind },
  { "socket_close", &qotrt_socket_close },
  { "socket_connect", &qotrt_socket_connect },
  { "socket_listen", &qotrt_socket_listen },
  { "socket_local_addr", &qotrt_socket_local_addr },
  { "socket_new", &qotrt_socket_new },
  { "socket_recv", &qotrt_socket_recv },
  { "socket_recv_line", &qotrt_socket_recv_line },
  { "socket_remote_addr", &qotrt_socket_remote_addr },
  { "socket_resolve", &qotrt_socket_resolve },
  { "socket_select", &qotrt_socket_select },
  { "socket_send", &qotrt_socket_send },
  { "socket_send_all", &qotrt_socket_send_all },
  { "socket_set_nodelay", &qotrt_socket_set_nodelay },
  { "socket_set_timeout", &qotrt_socket_set_timeout },
  { "socket_udp_new", &qotrt_socket_udp_new },
  { "socket_udp_recv", &qotrt_socket_udp_recv },
  { "socket_udp_send", &qotrt_socket_udp_send },
  { "stderr_write", &qotrt_stderr_write },
  { "stdin_read_line", &qotrt_stdin_read_line },
  { "stdout_write", &qotrt_stdout_write },
  { "str", &qotrt_strings },
  { "str_byte_at", &qotrt_str_byte_at },
  { "str_cmp", &qotrt_str_cmp },
  { "str_contains", &qotrt_str_contains },
  { "str_count", &qotrt_str_count },
  { "str_empty", &qotrt_str_empty },
  { "str_ends_with", &qotrt_str_ends_with },
  { "str_eq_ignore_case", &qotrt_str_eq_ignore_case },
  { "str_find", &qotrt_str_find },
  { "str_format", &qotrt_str_format },
  { "str_hash", &qotrt_str_hash },
  { "str_index_of_any", &qotrt_str_index_of_any },
  { "str_join", &qotrt_str_join },
  { "str_len", &qotrt_str_len },
  { "str_lower", &qotrt_str_lower },
  { "str_ltrim", &qotrt_str_ltrim },
  { "str_pad_left", &qotrt_str_pad_left },
  { "str_pad_right", &qotrt_str_pad_right },
  { "str_repeat", &qotrt_str_repeat },
  { "str_replace", &qotrt_str_replace },
  { "str_replace_n", &qotrt_str_replace_n },
  { "str_reverse", &qotrt_str_reverse },
  { "str_rfind", &qotrt_str_rfind },
  { "str_rtrim", &qotrt_str_rtrim },
  { "str_slice", &qotrt_str_slice },
  { "str_split", &qotrt_str_split },
  { "str_split_lines", &qotrt_str_split_lines },
  { "str_split_n", &qotrt_str_split_n },
  { "str_starts_with", &qotrt_str_starts_with },
  { "str_starts_with_any", &qotrt_str_starts_with_any },
  { "str_to_int", &qotrt_str_to_int },
  { "str_to_num", &qotrt_str_to_num },
  { "str_trim", &qotrt_str_trim },
  { "str_upper", &qotrt_str_upper },
  { "str_utf8_valid", &qotrt_str_utf8_valid },
  { "strings", &qotrt_strings },
  { "tan", &qotrt_tan },
  { "time_date_parts", &qotrt_time_date_parts },
  { "time_make", &qotrt_time_make },
  { "time_monotonic", &qotrt_time_monotonic },
  { "time_monotonic_ms", &qotrt_time_monotonic_ms },
  { "time_monotonic_us", &qotrt_time_monotonic_us },
  { "time_now", &qotrt_time_now },
  { "time_now_ms", &qotrt_time_now_ms },
  { "time_now_us", &qotrt_time_now_us },
  { "time_parse", &qotrt_time_parse },
  { "time_sleep_ms", &qotrt_time_sleep_ms },
  { "time_strftime", &qotrt_time_strftime },
  { "time_utc_parts", &qotrt_time_utc_parts },
  { "time_zone_offset", &qotrt_time_zone_offset },
  { "tls_alpn", &qotrt_tls_alpn },
  { "tls_cipher", &qotrt_tls_cipher },
  { "tls_connect", &qotrt_tls_connect },
  { "tls_connect_h1", &qotrt_tls_connect_h1 },
  { "tls_last_error", &qotrt_tls_last_error },
  { "tls_peer_subject", &qotrt_tls_peer_subject },
  { "tls_pending", &qotrt_tls_pending },
  { "tls_upgrade", &qotrt_tls_upgrade },
  { "to_any", &qotrt_identity },
  { "to_array", &qotrt_to_array },
  { "to_bool", &qotrt_to_bool },
  { "to_f32", &qotrt_to_f32 },
  { "to_f64", &qotrt_to_f64 },
  { "to_i32", &qotrt_to_i32 },
  { "to_i64", &qotrt_to_i64 },
  { "to_num", &qotrt_to_num },
  { "to_u32", &qotrt_to_u32 },
  { "to_u64", &qotrt_to_u64 },
  { "type", &qotrt_type },
  { "type_is", &qotrt_type_is },
  { "type_of", &qotrt_type_of },
  { "url_decode", &qotrt_url_decode },
  { "url_encode", &qotrt_url_encode },
  { "username", &qotrt_username },
  { "utf8_char_count", &qotrt_utf8_char_count },
  { "utf8_decode", &qotrt_utf8_decode },
  { "utf8_encode", &qotrt_utf8_encode },
  { "vg_animate", &qotrt_vg_animate },
  { "vg_animate_stop", &qotrt_vg_animate_stop },
  { "vg_apply_tpl", &qotrt_vg_apply_tpl },
  { "vg_backend", &qotrt_vg_backend },
  { "vg_bind", &qotrt_vg_bind },
  { "vg_brush_bitmap", &qotrt_vg_brush_bitmap },
  { "vg_brush_extend", &qotrt_vg_brush_extend },
  { "vg_brush_free", &qotrt_vg_brush_free },
  { "vg_brush_linear", &qotrt_vg_brush_linear },
  { "vg_brush_radial", &qotrt_vg_brush_radial },
  { "vg_brush_radial_focus", &qotrt_vg_brush_radial_focus },
  { "vg_brush_solid", &qotrt_vg_brush_solid },
  { "vg_brush_transform", &qotrt_vg_brush_transform },
  { "vg_button_set_border_radius", &qotrt_vg_button_set_border_radius },
  { "vg_button_set_color", &qotrt_vg_button_set_color },
  { "vg_button_set_font_size", &qotrt_vg_button_set_font_size },
  { "vg_button_set_hover_color", &qotrt_vg_button_set_hover_color },
  { "vg_button_set_text", &qotrt_vg_button_set_text },
  { "vg_button_set_text_color", &qotrt_vg_button_set_text_color },
  { "vg_canvas_on_draw", &qotrt_vg_canvas_on_draw },
  { "vg_card_set_bg_color", &qotrt_vg_card_set_bg_color },
  { "vg_card_set_border_radius", &qotrt_vg_card_set_border_radius },
  { "vg_card_set_elevation", &qotrt_vg_card_set_elevation },
  { "vg_card_set_title", &qotrt_vg_card_set_title },
  { "vg_checkbox_get_checked", &qotrt_vg_checkbox_get_checked },
  { "vg_checkbox_set_checked", &qotrt_vg_checkbox_set_checked },
  { "vg_clear_tpl", &qotrt_vg_clear_tpl },
  { "vg_clipboard_get", &qotrt_vg_clipboard_get },
  { "vg_clipboard_set", &qotrt_vg_clipboard_set },
  { "vg_close_window", &qotrt_vg_close_window },
  { "vg_colorpicker_get_rgb", &qotrt_vg_colorpicker_get_rgb },
  { "vg_colorpicker_set_rgb", &qotrt_vg_colorpicker_set_rgb },
  { "vg_combobox_add_item", &qotrt_vg_combobox_add_item },
  { "vg_combobox_clear", &qotrt_vg_combobox_clear },
  { "vg_combobox_get_selected", &qotrt_vg_combobox_get_selected },
  { "vg_combobox_set_selected", &qotrt_vg_combobox_set_selected },
  { "vg_create_button", &qotrt_vg_create_button },
  { "vg_create_canvas", &qotrt_vg_create_canvas },
  { "vg_create_card", &qotrt_vg_create_card },
  { "vg_create_checkbox", &qotrt_vg_create_checkbox },
  { "vg_create_colorpicker", &qotrt_vg_create_colorpicker },
  { "vg_create_combobox", &qotrt_vg_create_combobox },
  { "vg_create_datepicker", &qotrt_vg_create_datepicker },
  { "vg_create_image", &qotrt_vg_create_image },
  { "vg_create_label", &qotrt_vg_create_label },
  { "vg_create_listbox", &qotrt_vg_create_listbox },
  { "vg_create_menu", &qotrt_vg_create_menu },
  { "vg_create_progressbar", &qotrt_vg_create_progressbar },
  { "vg_create_scrollpane", &qotrt_vg_create_scrollpane },
  { "vg_create_slider", &qotrt_vg_create_slider },
  { "vg_create_spinner", &qotrt_vg_create_spinner },
  { "vg_create_tabcontrol", &qotrt_vg_create_tabcontrol },
  { "vg_create_table", &qotrt_vg_create_table },
  { "vg_create_textbox", &qotrt_vg_create_textbox },
  { "vg_create_toggle", &qotrt_vg_create_toggle },
  { "vg_create_vlist", &qotrt_vg_create_vlist },
  { "vg_create_window", &qotrt_vg_create_window },
  { "vg_datepicker_get_date", &qotrt_vg_datepicker_get_date },
  { "vg_datepicker_set_date", &qotrt_vg_datepicker_set_date },
  { "vg_destroy", &qotrt_vg_destroy },
  { "vg_draw_fill_ellipse", &qotrt_vg_draw_fill_ellipse },
  { "vg_draw_fill_ellipse_brush", &qotrt_vg_draw_fill_ellipse_brush },
  { "vg_draw_fill_rect", &qotrt_vg_draw_fill_rect },
  { "vg_draw_fill_rect_brush", &qotrt_vg_draw_fill_rect_brush },
  { "vg_draw_fill_round_rect", &qotrt_vg_draw_fill_round_rect },
  { "vg_draw_fill_round_rect_brush", &qotrt_vg_draw_fill_round_rect_brush },
  { "vg_draw_gradient_rect", &qotrt_vg_draw_gradient_rect },
  { "vg_draw_image", &qotrt_vg_draw_image },
  { "vg_draw_image_ex", &qotrt_vg_draw_image_ex },
  { "vg_draw_image_round", &qotrt_vg_draw_image_round },
  { "vg_draw_line", &qotrt_vg_draw_line },
  { "vg_draw_measure_text", &qotrt_vg_draw_measure_text },
  { "vg_draw_measure_text_ex", &qotrt_vg_draw_measure_text_ex },
  { "vg_draw_pop_blend", &qotrt_vg_draw_pop_blend },
  { "vg_draw_pop_blur", &qotrt_vg_draw_pop_blur },
  { "vg_draw_pop_clip", &qotrt_vg_draw_pop_clip },
  { "vg_draw_pop_mask", &qotrt_vg_draw_pop_mask },
  { "vg_draw_pop_shadow", &qotrt_vg_draw_pop_shadow },
  { "vg_draw_pop_transform", &qotrt_vg_draw_pop_transform },
  { "vg_draw_push_blend", &qotrt_vg_draw_push_blend },
  { "vg_draw_push_blur", &qotrt_vg_draw_push_blur },
  { "vg_draw_push_clip", &qotrt_vg_draw_push_clip },
  { "vg_draw_push_clip_path", &qotrt_vg_draw_push_clip_path },
  { "vg_draw_push_mask", &qotrt_vg_draw_push_mask },
  { "vg_draw_push_rotate", &qotrt_vg_draw_push_rotate },
  { "vg_draw_push_scale", &qotrt_vg_draw_push_scale },
  { "vg_draw_push_shadow", &qotrt_vg_draw_push_shadow },
  { "vg_draw_push_translate", &qotrt_vg_draw_push_translate },
  { "vg_draw_stroke_ellipse", &qotrt_vg_draw_stroke_ellipse },
  { "vg_draw_stroke_ellipse_brush", &qotrt_vg_draw_stroke_ellipse_brush },
  { "vg_draw_stroke_rect", &qotrt_vg_draw_stroke_rect },
  { "vg_draw_stroke_rect_brush", &qotrt_vg_draw_stroke_rect_brush },
  { "vg_draw_stroke_round_rect", &qotrt_vg_draw_stroke_round_rect },
  { "vg_draw_stroke_round_rect_brush", &qotrt_vg_draw_stroke_round_rect_brush },
  { "vg_draw_text", &qotrt_vg_draw_text },
  { "vg_draw_text_ex", &qotrt_vg_draw_text_ex },
  { "vg_easing", &qotrt_vg_easing },
  { "vg_geo_hit", &qotrt_vg_geo_hit },
  { "vg_get_pos", &qotrt_vg_get_pos },
  { "vg_get_size", &qotrt_vg_get_size },
  { "vg_image_free", &qotrt_vg_image_free },
  { "vg_image_load", &qotrt_vg_image_load },
  { "vg_image_size", &qotrt_vg_image_size },
  { "vg_init", &qotrt_vg_init },
  { "vg_label_set_font_size", &qotrt_vg_label_set_font_size },
  { "vg_label_set_text", &qotrt_vg_label_set_text },
  { "vg_label_set_text_color", &qotrt_vg_label_set_text_color },
  { "vg_last_error", &qotrt_vg_last_error },
  { "vg_layout_add", &qotrt_vg_layout_add },
  { "vg_layout_begin", &qotrt_vg_layout_begin },
  { "vg_layout_cols", &qotrt_vg_layout_cols },
  { "vg_layout_end", &qotrt_vg_layout_end },
  { "vg_layout_padding", &qotrt_vg_layout_padding },
  { "vg_layout_props", &qotrt_vg_layout_props },
  { "vg_layout_spacing", &qotrt_vg_layout_spacing },
  { "vg_list_add_item", &qotrt_vg_list_add_item },
  { "vg_list_draw_count", &qotrt_vg_list_draw_count },
  { "vg_list_on_data", &qotrt_vg_list_on_data },
  { "vg_list_set_count", &qotrt_vg_list_set_count },
  { "vg_listbox_add_item", &qotrt_vg_listbox_add_item },
  { "vg_listbox_clear", &qotrt_vg_listbox_clear },
  { "vg_listbox_get_selected", &qotrt_vg_listbox_get_selected },
  { "vg_listbox_set_selected", &qotrt_vg_listbox_set_selected },
  { "vg_menu_add_item", &qotrt_vg_menu_add_item },
  { "vg_menu_bg", &qotrt_vg_menu_bg },
  { "vg_menu_border", &qotrt_vg_menu_border },
  { "vg_menu_destroy", &qotrt_vg_menu_destroy },
  { "vg_menu_hover_bg", &qotrt_vg_menu_hover_bg },
  { "vg_menu_popup", &qotrt_vg_menu_popup },
  { "vg_menu_separator", &qotrt_vg_menu_separator },
  { "vg_menu_text_color", &qotrt_vg_menu_text_color },
  { "vg_off_frame", &qotrt_vg_off_frame },
  { "vg_on_change", &qotrt_vg_on_change },
  { "vg_on_click", &qotrt_vg_on_click },
  { "vg_on_close", &qotrt_vg_on_close },
  { "vg_on_drop", &qotrt_vg_on_drop },
  { "vg_on_frame", &qotrt_vg_on_frame },
  { "vg_on_key", &qotrt_vg_on_key },
  { "vg_on_load", &qotrt_vg_on_load },
  { "vg_on_menu", &qotrt_vg_on_menu },
  { "vg_on_mouse", &qotrt_vg_on_mouse },
  { "vg_on_paint", &qotrt_vg_on_paint },
  { "vg_on_resize", &qotrt_vg_on_resize },
  { "vg_on_scroll", &qotrt_vg_on_scroll },
  { "vg_on_select", &qotrt_vg_on_select },
  { "vg_on_text", &qotrt_vg_on_text },
  { "vg_path_arc", &qotrt_vg_path_arc },
  { "vg_path_begin", &qotrt_vg_path_begin },
  { "vg_path_bounds", &qotrt_vg_path_bounds },
  { "vg_path_close", &qotrt_vg_path_close },
  { "vg_path_curve_to", &qotrt_vg_path_curve_to },
  { "vg_path_dash", &qotrt_vg_path_dash },
  { "vg_path_ellipse", &qotrt_vg_path_ellipse },
  { "vg_path_fill", &qotrt_vg_path_fill },
  { "vg_path_fill_brush", &qotrt_vg_path_fill_brush },
  { "vg_path_free", &qotrt_vg_path_free },
  { "vg_path_hit", &qotrt_vg_path_hit },
  { "vg_path_line_cap", &qotrt_vg_path_line_cap },
  { "vg_path_line_join", &qotrt_vg_path_line_join },
  { "vg_path_line_to", &qotrt_vg_path_line_to },
  { "vg_path_miter_limit", &qotrt_vg_path_miter_limit },
  { "vg_path_move_to", &qotrt_vg_path_move_to },
  { "vg_path_quad_to", &qotrt_vg_path_quad_to },
  { "vg_path_rect", &qotrt_vg_path_rect },
  { "vg_path_round_rect", &qotrt_vg_path_round_rect },
  { "vg_path_store", &qotrt_vg_path_store },
  { "vg_path_stroke", &qotrt_vg_path_stroke },
  { "vg_path_stroke_brush", &qotrt_vg_path_stroke_brush },
  { "vg_path_stroke_hit", &qotrt_vg_path_stroke_hit },
  { "vg_path_svg_arc", &qotrt_vg_path_svg_arc },
  { "vg_poll_event", &qotrt_vg_poll_event },
  { "vg_prevent_close", &qotrt_vg_prevent_close },
  { "vg_progressbar_get_value", &qotrt_vg_progressbar_get_value },
  { "vg_progressbar_set_border_radius", &qotrt_vg_progressbar_set_border_radius },
  { "vg_progressbar_set_color", &qotrt_vg_progressbar_set_color },
  { "vg_progressbar_set_value", &qotrt_vg_progressbar_set_value },
  { "vg_request_frame", &qotrt_vg_request_frame },
  { "vg_rich_add", &qotrt_vg_rich_add },
  { "vg_rich_add_brush", &qotrt_vg_rich_add_brush },
  { "vg_rich_add_weight", &qotrt_vg_rich_add_weight },
  { "vg_rich_begin", &qotrt_vg_rich_begin },
  { "vg_rich_draw", &qotrt_vg_rich_draw },
  { "vg_rich_line_height", &qotrt_vg_rich_line_height },
  { "vg_rich_measure", &qotrt_vg_rich_measure },
  { "vg_rich_spacing", &qotrt_vg_rich_spacing },
  { "vg_run", &qotrt_vg_run },
  { "vg_scroll_attach", &qotrt_vg_scroll_attach },
  { "vg_scroll_content", &qotrt_vg_scroll_content },
  { "vg_scroll_offset", &qotrt_vg_scroll_offset },
  { "vg_scroll_style", &qotrt_vg_scroll_style },
  { "vg_scroll_to", &qotrt_vg_scroll_to },
  { "vg_set_dialog_result", &qotrt_vg_set_dialog_result },
  { "vg_set_enabled", &qotrt_vg_set_enabled },
  { "vg_set_font", &qotrt_vg_set_font },
  { "vg_set_opacity", &qotrt_vg_set_opacity },
  { "vg_set_position", &qotrt_vg_set_position },
  { "vg_set_size", &qotrt_vg_set_size },
  { "vg_set_theme", &qotrt_vg_set_theme },
  { "vg_set_visible", &qotrt_vg_set_visible },
  { "vg_set_window_bg_gradient", &qotrt_vg_set_window_bg_gradient },
  { "vg_set_window_bg_rgba", &qotrt_vg_set_window_bg_rgba },
  { "vg_set_window_borderless", &qotrt_vg_set_window_borderless },
  { "vg_set_window_round", &qotrt_vg_set_window_round },
  { "vg_set_window_size", &qotrt_vg_set_window_size },
  { "vg_set_window_title", &qotrt_vg_set_window_title },
  { "vg_set_window_topmost", &qotrt_vg_set_window_topmost },
  { "vg_show_dialog", &qotrt_vg_show_dialog },
  { "vg_show_window", &qotrt_vg_show_window },
  { "vg_slider_get_value", &qotrt_vg_slider_get_value },
  { "vg_slider_set_fill_color", &qotrt_vg_slider_set_fill_color },
  { "vg_slider_set_value", &qotrt_vg_slider_set_value },
  { "vg_spinner_start", &qotrt_vg_spinner_start },
  { "vg_spinner_stop", &qotrt_vg_spinner_stop },
  { "vg_style_bg", &qotrt_vg_style_bg },
  { "vg_style_bg_gradient", &qotrt_vg_style_bg_gradient },
  { "vg_style_border", &qotrt_vg_style_border },
  { "vg_style_flags", &qotrt_vg_style_flags },
  { "vg_style_padding", &qotrt_vg_style_padding },
  { "vg_style_radius", &qotrt_vg_style_radius },
  { "vg_style_reset", &qotrt_vg_style_reset },
  { "vg_style_state_bg", &qotrt_vg_style_state_bg },
  { "vg_style_state_text", &qotrt_vg_style_state_text },
  { "vg_style_text", &qotrt_vg_style_text },
  { "vg_surface", &qotrt_vg_surface },
  { "vg_surface_begin", &qotrt_vg_surface_begin },
  { "vg_surface_draw", &qotrt_vg_surface_draw },
  { "vg_surface_end", &qotrt_vg_surface_end },
  { "vg_surface_free", &qotrt_vg_surface_free },
  { "vg_surface_pixel", &qotrt_vg_surface_pixel },
  { "vg_tabcontrol_add_tab", &qotrt_vg_tabcontrol_add_tab },
  { "vg_tabcontrol_set_selected", &qotrt_vg_tabcontrol_set_selected },
  { "vg_table_add_column", &qotrt_vg_table_add_column },
  { "vg_table_add_row", &qotrt_vg_table_add_row },
  { "vg_table_get_selected", &qotrt_vg_table_get_selected },
  { "vg_table_set_cell", &qotrt_vg_table_set_cell },
  { "vg_table_set_selected", &qotrt_vg_table_set_selected },
  { "vg_take_drop_file", &qotrt_vg_take_drop_file },
  { "vg_taskbar_progress", &qotrt_vg_taskbar_progress },
  { "vg_taskbar_state", &qotrt_vg_taskbar_state },
  { "vg_textbox_get_text", &qotrt_vg_textbox_get_text },
  { "vg_textbox_set_font_size", &qotrt_vg_textbox_set_font_size },
  { "vg_textbox_set_placeholder", &qotrt_vg_textbox_set_placeholder },
  { "vg_textbox_set_text", &qotrt_vg_textbox_set_text },
  { "vg_textbox_set_text_color", &qotrt_vg_textbox_set_text_color },
  { "vg_textstyle", &qotrt_vg_textstyle },
  { "vg_textstyle_free", &qotrt_vg_textstyle_free },
  { "vg_toast", &qotrt_vg_toast },
  { "vg_toast_style", &qotrt_vg_toast_style },
  { "vg_toggle_get_checked", &qotrt_vg_toggle_get_checked },
  { "vg_toggle_set_checked", &qotrt_vg_toggle_set_checked },
  { "vg_tpl_create", &qotrt_vg_tpl_create },
  { "vg_tpl_default", &qotrt_vg_tpl_default },
  { "vg_tpl_free", &qotrt_vg_tpl_free },
  { "vg_tpl_part", &qotrt_vg_tpl_part },
  { "vg_tpl_part_dyn", &qotrt_vg_tpl_part_dyn },
  { "vg_tpl_part_text", &qotrt_vg_tpl_part_text },
  { "vg_tpl_state", &qotrt_vg_tpl_state },
  { "vg_tpl_transition", &qotrt_vg_tpl_transition },
  { "vg_unbind", &qotrt_vg_unbind },
  { "vg_uninit", &qotrt_vg_uninit },
  { "vg_wait_event", &qotrt_vg_wait_event },
  { "vg_window_accept_files", &qotrt_vg_window_accept_files },
  { "vg_window_backdrop", &qotrt_vg_window_backdrop },
  { "vg_window_client_size", &qotrt_vg_window_client_size },
  { "vg_window_drag", &qotrt_vg_window_drag },
  { "vg_window_maximize", &qotrt_vg_window_maximize },
  { "vg_window_minimize", &qotrt_vg_window_minimize },
  { "vg_window_restore", &qotrt_vg_window_restore },
  { "vg_window_transparent", &qotrt_vg_window_transparent },
};
const int kBuiltinDispatchCount =
    (int)(sizeof(kBuiltinDispatch) / sizeof(kBuiltinDispatch[0]));

}  // namespace qotc
