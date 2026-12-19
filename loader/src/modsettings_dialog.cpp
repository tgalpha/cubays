#include <windows.h>
#include <charconv>
#include <cstring>
#include "../res/modsettings_ids.h"
#include "i18n.h"
#include "log.h"
#include "modsettings_dialog.h"
#include "runtime.h"
#include "settingtext.h"

namespace cucu::modsettings {
namespace {

struct Dialog {
    std::string id;
    std::vector<Field> fields;
    bool zh = std::strcmp(i18n::uiLanguage(), "zh") == 0;
    int index = 0;

    std::wstring label(const std::string& en, const std::string& cn) const
    {
        return widen(zh && !cn.empty() ? cn : en);
    }

    void show(HWND w)
    {
        const auto& field = fields[index];
        const auto& d = field.spec;
        SetDlgItemTextW(w, IDC_SETTINGS_TITLE, label(d.labelEn, d.labelZh).c_str());
        SetDlgItemTextW(w, IDC_SETTINGS_HINT, label(d.hintEn, d.hintZh).c_str());
        HWND combo = GetDlgItem(w, IDC_SETTINGS_CHOICE), edit = GetDlgItem(w, IDC_SETTINGS_TEXT);
        bool choice = d.type == CU_SETTING_CHOICE || d.type == CU_SETTING_BOOL;
        ShowWindow(combo, choice ? SW_SHOW : SW_HIDE);
        ShowWindow(edit, choice ? SW_HIDE : SW_SHOW);
        std::wstring range;
        if (choice) {
            SendMessageW(combo, CB_RESETCONTENT, 0, 0);
            size_t selected = 0;
            if (d.type == CU_SETTING_BOOL) {
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)(zh ? L"关闭" : L"Off"));
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)(zh ? L"开启" : L"On"));
                selected = field.value == "true";
            } else {
                for (size_t i = 0; i < d.optValue.size(); ++i) {
                    auto text = label(d.optEn[i], d.optZh[i]);
                    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
                    if (field.value == d.optValue[i]) selected = i;
                }
            }
            SendMessageW(combo, CB_SETCURSEL, selected, 0);
        } else {
            const bool number = d.type == CU_SETTING_INT;
            SendMessageW(edit, EM_SETLIMITTEXT, number ? 12 : d.max, 0);
            SetWindowTextW(edit, widen(field.value).c_str());
            if (number)
                range = std::to_wstring(d.min) + L" – " + std::to_wstring(d.max) + L" " + label(d.unitsEn, d.unitsZh);
            else
                range = std::to_wstring(d.max) + (zh ? L" 字节上限 (UTF-8)" : L" bytes maximum (UTF-8)");
        }
        SetDlgItemTextW(w, IDC_SETTINGS_RANGE, range.c_str());
    }

    bool capture(HWND w)
    {
        auto& field = fields[index];
        const auto& d = field.spec;
        if (d.type == CU_SETTING_CHOICE || d.type == CU_SETTING_BOOL) {
            auto n = SendDlgItemMessageW(w, IDC_SETTINGS_CHOICE, CB_GETCURSEL, 0, 0);
            if (n < 0) return false;
            if (d.type == CU_SETTING_BOOL) field.value = n ? "true" : "false";
            else if (size_t(n) < d.optValue.size()) field.value = d.optValue[n];
            else return false;
            return true;
        }
        wchar_t buf[settingtext::kMaxMaxLength + 1]{};
        GetDlgItemTextW(w, IDC_SETTINGS_TEXT, buf, _countof(buf));
        auto value = narrow(buf);
        if (d.type == CU_SETTING_INT) {
            int n = 0;
            auto end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, n);
            if (parsed.ec != std::errc{} || parsed.ptr != end || n < d.min || n > d.max) return false;
            value = std::to_string(n);
        } else if (value.size() > size_t(d.max)) return false;
        field.value = std::move(value);
        return true;
    }
};

INT_PTR CALLBACK dialogProc(HWND w, UINT message, WPARAM wp, LPARAM lp)
{
    auto* dlg = reinterpret_cast<Dialog*>(GetWindowLongPtrW(w, DWLP_USER));
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(w, DWLP_USER, lp);
        dlg = reinterpret_cast<Dialog*>(lp);
        SetWindowTextW(w, (L"Cubays  ·  " + widen(dlg->id)).c_str());
        if (dlg->zh) {
            SetDlgItemTextW(w, IDOK, L"保存");
            SetDlgItemTextW(w, IDCANCEL, L"取消");
            SetDlgItemTextW(w, IDC_SETTINGS_RESET, L"恢复默认值");
        }
        for (const auto& field : dlg->fields) {
            auto text = dlg->label(field.spec.labelEn, field.spec.labelZh);
            if (SendDlgItemMessageW(w, IDC_SETTINGS_LIST, LB_ADDSTRING, 0, (LPARAM)text.c_str()) < 0) {
                EndDialog(w, IDCANCEL);
                return TRUE;
            }
        }
        SendDlgItemMessageW(w, IDC_SETTINGS_LIST, LB_SETCURSEL, 0, 0);
        dlg->show(w);
        return TRUE;
    }
    if (message != WM_COMMAND || !dlg) return FALSE;
    int id = LOWORD(wp);
    if (id == IDCANCEL) { EndDialog(w, IDCANCEL); return TRUE; }
    if (id == IDC_SETTINGS_RESET) {
        auto& field = dlg->fields[dlg->index];
        field.value = field.spec.def;
        dlg->show(w);
        return TRUE;
    }
    if (id != IDOK && !(id == IDC_SETTINGS_LIST && HIWORD(wp) == LBN_SELCHANGE)) return FALSE;
    if (!dlg->capture(w)) {
        SendDlgItemMessageW(w, IDC_SETTINGS_LIST, LB_SETCURSEL, dlg->index, 0);
        MessageBoxW(w, dlg->zh ? L"请按提示的范围输入值。" : L"Enter a value within the displayed limits.",
                    L"Cubays", MB_OK | MB_ICONWARNING);
        return TRUE;
    }
    if (id == IDC_SETTINGS_LIST) {
        auto n = SendDlgItemMessageW(w, id, LB_GETCURSEL, 0, 0);
        if (n >= 0 && size_t(n) < dlg->fields.size()) {
            dlg->index = int(n);
            dlg->show(w);
        }
        return TRUE;
    }
    for (auto& field : dlg->fields) {
        if (field.value == field.initial) continue;
        if (!saveField(dlg->id, field)) {
            MessageBoxW(w, dlg->zh ? L"部分设置未能保存。请重新打开设置并检查日志。"
                                   : L"Some changes could not be saved. Reopen settings and check the log.",
                        L"Cubays", MB_OK | MB_ICONERROR);
            return TRUE;
        }
        field.initial = field.value;
    }
    EndDialog(w, IDOK);
    return TRUE;
}
} // namespace

void openDialog(const std::string& id)
{
    Dialog dlg{ id, readFields(id) };
    if (dlg.fields.empty()) return;
    if (DialogBoxParamW(selfModule(), MAKEINTRESOURCEW(IDD_MOD_SETTINGS), GetActiveWindow(),
                        dialogProc, reinterpret_cast<LPARAM>(&dlg)) == -1)
        CU_LOGE("settings: dialog creation failed (%lu)", GetLastError());
}
} // namespace cucu::modsettings
