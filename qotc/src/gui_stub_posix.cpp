// 由 qotc/tools/gen_gui_stub_posix.py 生成 —— 请勿手改。
// POSIX 没有 Direct2D：`vg_*` 内建的 runtime 实现在 Windows 侧
// （ot-asset/c/wingui/qotrt_gui.cpp）。这里给出同签名桩，只为让 S4 直译器
// 在 POSIX 可链接；被调用时返回 none（runtime 的失败约定）。
#include "qotc/interp.h"

extern "C" V16 qotrt_vg_animate(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_animate_stop(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_apply_tpl(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_backend(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_bind(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_bitmap(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_extend(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_linear(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_radial(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_radial_focus(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_solid(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_brush_transform(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_border_radius(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_font_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_hover_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_button_set_text_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_canvas_on_draw(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_card_set_bg_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_card_set_border_radius(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_card_set_elevation(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_card_set_title(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_checkbox_get_checked(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_checkbox_set_checked(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_clear_tpl(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_clipboard_get(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_clipboard_set(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_close_window(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_colorpicker_get_rgb(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_colorpicker_set_rgb(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_combobox_add_item(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_combobox_clear(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_combobox_get_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_combobox_set_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_button(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_canvas(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_card(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_checkbox(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_colorpicker(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_combobox(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_datepicker(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_image(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_label(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_listbox(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_menu(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_progressbar(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_scrollpane(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_slider(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_spinner(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_tabcontrol(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_table(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_textbox(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_toggle(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_vlist(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_create_window(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_datepicker_get_date(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_datepicker_set_date(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_destroy(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_ellipse(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_ellipse_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_rect_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_round_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_fill_round_rect_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_gradient_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_image(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_image_ex(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_image_round(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_line(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_measure_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_measure_text_ex(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_blend(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_blur(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_clip(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_mask(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_shadow(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_pop_transform(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_blend(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_blur(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_clip(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_clip_path(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_mask(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_rotate(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_scale(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_shadow(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_push_translate(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_ellipse(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_ellipse_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_rect_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_round_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_stroke_round_rect_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_draw_text_ex(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_easing(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_geo_hit(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_get_pos(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_get_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_image_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_image_load(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_image_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_init(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_label_set_font_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_label_set_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_label_set_text_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_last_error(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_add(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_begin(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_cols(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_end(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_padding(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_props(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_layout_spacing(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_list_add_item(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_list_draw_count(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_list_on_data(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_list_set_count(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_listbox_add_item(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_listbox_clear(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_listbox_get_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_listbox_set_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_add_item(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_bg(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_border(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_destroy(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_hover_bg(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_popup(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_separator(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_menu_text_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_off_frame(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_change(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_click(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_close(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_drop(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_frame(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_key(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_load(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_menu(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_mouse(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_paint(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_resize(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_scroll(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_select(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_on_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_arc(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_begin(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_bounds(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_close(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_curve_to(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_dash(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_ellipse(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_fill(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_fill_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_hit(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_line_cap(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_line_join(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_line_to(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_miter_limit(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_move_to(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_quad_to(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_round_rect(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_store(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_stroke(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_stroke_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_stroke_hit(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_path_svg_arc(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_poll_event(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_prevent_close(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_progressbar_get_value(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_progressbar_set_border_radius(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_progressbar_set_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_progressbar_set_value(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_request_frame(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_add(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_add_brush(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_add_weight(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_begin(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_draw(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_line_height(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_measure(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_rich_spacing(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_run(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_scroll_attach(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_scroll_content(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_scroll_offset(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_scroll_style(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_scroll_to(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_dialog_result(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_enabled(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_font(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_opacity(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_position(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_theme(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_visible(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_bg_gradient(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_bg_rgba(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_borderless(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_round(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_title(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_set_window_topmost(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_show_dialog(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_show_window(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_slider_get_value(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_slider_set_fill_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_slider_set_value(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_spinner_start(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_spinner_stop(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_bg(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_bg_gradient(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_border(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_flags(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_padding(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_radius(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_reset(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_state_bg(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_state_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_style_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface_begin(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface_draw(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface_end(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_surface_pixel(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tabcontrol_add_tab(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tabcontrol_set_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_table_add_column(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_table_add_row(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_table_get_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_table_set_cell(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_table_set_selected(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_take_drop_file(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_taskbar_progress(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_taskbar_state(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textbox_get_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textbox_set_font_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textbox_set_placeholder(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textbox_set_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textbox_set_text_color(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textstyle(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_textstyle_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_toast(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_toast_style(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_toggle_get_checked(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_toggle_set_checked(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_create(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_default(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_free(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_part(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_part_dyn(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_part_text(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_state(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_tpl_transition(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_unbind(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_uninit(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_wait_event(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_accept_files(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_backdrop(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_client_size(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_drag(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_maximize(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_minimize(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_restore(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

extern "C" V16 qotrt_vg_window_transparent(V16 *args, int argc) {
    (void)args;
    (void)argc;
    return qotrt_none_v();
}

