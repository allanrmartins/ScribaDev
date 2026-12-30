#pragma once
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scriba {
using Tokens = std::map<std::string,std::string>;

// Resolve in one pass. A path supplied by a user can itself contain a token.
inline std::string stylesheet(const Tokens& tokens) {
    static const std::string source = R"QSS(
    QWidget {
        background-color: ${bg};
        color: ${text};
        font-family: ${ui};
        font-size: ${font_size}pt;
    }

    QPushButton {
        background-color: ${surface};
        color: ${text};
        border: 1px solid ${border};
        border-radius: ${radius}px;
        padding: 6px 16px;
        min-height: 18px;
    }
    QPushButton:hover { background-color: ${border}; }
    QPushButton:pressed { background-color: ${field}; }
    QPushButton:disabled { color: ${faint}; border-color: ${field}; }

    QPushButton[kind="primary"] {
        background-color: ${accent};
        color: ${on_accent};
        border: none;
        font-weight: bold;
    }
    QPushButton[kind="primary"]:hover { background-color: ${accent_hover}; }
    QPushButton[kind="primary"]:pressed { background-color: ${accent_press}; }

    /* botão de ícone (find, command bar, expander) — leve, com hover discreto */
    QToolButton {
        background: transparent;
        border: 1px solid transparent;
        border-radius: ${radius}px;
        padding: 4px 6px;
        color: ${text};
    }
    QToolButton:hover { background-color: ${surface}; border-color: ${border}; }
    QToolButton:pressed { background-color: ${field}; }
    QToolButton:checked { background-color: ${field}; }
    QToolButton::menu-indicator { image: none; }

    /* expander (cabeçalho colapsável): a linha inteira é clicável, sem caixa */
    QToolButton[expander="true"] {
        border: none; background: transparent;
        color: ${accent_hover}; font-weight: bold; font-size: 11pt;
        padding: 2px 0;
    }
    QToolButton[expander="true"]:hover { color: ${accent}; background: transparent; }

    QLineEdit, QPlainTextEdit, QTextEdit, QSpinBox, QDoubleSpinBox, QComboBox, QDateEdit, QTimeEdit {
        background-color: ${field};
        color: ${text};
        border: 1px solid ${border};
        border-radius: ${field_radius}px;
        padding: 7px 11px;
        selection-background-color: ${selection_bg};
        selection-color: ${selection_fg};
    }
    /* hover: sinaliza que o campo é editável antes de receber foco (ex.: título da nota,
       que sem isto parece um label). O foco (abaixo) vence quando ambos valem. */
    QLineEdit:hover, QPlainTextEdit:hover, QTextEdit:hover, QComboBox:hover, QDateEdit:hover, QTimeEdit:hover {
        border-color: ${border_strong};
    }
    QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus, QSpinBox:focus,
    QDoubleSpinBox:focus, QComboBox:focus, QDateEdit:focus, QTimeEdit:focus {
        border: 1px solid ${accent};
    }
    QLineEdit:disabled, QDateEdit:disabled, QTimeEdit:disabled, QComboBox:disabled {
        color: ${faint};
        background-color: ${bg};
    }

    QLabel { background: transparent; }
    QLabel[role="muted"] { color: ${muted}; }
    QLabel[role="ok"]     { color: ${ok}; }
    QLabel[role="warn"]   { color: ${warn}; }

    QToolTip {
        background-color: ${overlay};
        color: ${text};
        border: 1px solid ${border_strong};
        padding: 5px 8px;
    }

    QScrollBar:vertical { background: transparent; width: 12px; margin: 0; }
    QScrollBar::handle:vertical {
        background: ${border}; border-radius: 6px; min-height: 24px;
    }
    QScrollBar::handle:vertical:hover { background: ${border_strong}; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QScrollBar:horizontal { background: transparent; height: 12px; margin: 0; }
    QScrollBar::handle:horizontal {
        background: ${border}; border-radius: 6px; min-width: 24px;
    }
    QScrollBar::handle:horizontal:hover { background: ${border_strong}; }
    QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }

    /* seta do dropdown (combo) e do calendário (QDateEdit calendarPopup): a área é
       clicável; o triângulo é desenhado pelo widgets._ArrowStyle na cor do tema. */
    /* seta do dropdown (combo) e do calendário (QDateEdit calendarPopup). A seta vem
       de um SVG em arquivo (theme._arrow_icon_path) porque o Qt não carrega data:svg. */
    QComboBox::drop-down, QDateEdit::drop-down {
        subcontrol-origin: padding; subcontrol-position: center right;
        border: none; width: 22px; background: transparent;
    }
    QComboBox::down-arrow { image: url(${arrow_dn}); width: 12px; height: 12px; }
    QDateEdit::down-arrow { image: url(${cal_icon}); width: 15px; height: 15px; }

    QSpinBox::up-button, QDoubleSpinBox::up-button, QTimeEdit::up-button {
        subcontrol-origin: border; subcontrol-position: top right; width: 18px;
        border-left: 1px solid ${border}; border-top-right-radius: ${field_radius}px;
        background: ${surface};
    }
    QSpinBox::down-button, QDoubleSpinBox::down-button, QTimeEdit::down-button {
        subcontrol-origin: border; subcontrol-position: bottom right; width: 18px;
        border-left: 1px solid ${border}; border-bottom-right-radius: ${field_radius}px;
        background: ${surface};
    }
    QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QTimeEdit::up-button:hover,
    QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover, QTimeEdit::down-button:hover {
        background: ${border};
    }
    QSpinBox::up-arrow, QDoubleSpinBox::up-arrow, QTimeEdit::up-arrow { image: url(${arrow_up}); width: 10px; height: 10px; }
    QSpinBox::down-arrow, QDoubleSpinBox::down-arrow, QTimeEdit::down-arrow { image: url(${arrow_dn}); width: 10px; height: 10px; }

    QComboBox QAbstractItemView {
        background-color: ${overlay};
        color: ${text};
        border: 1px solid ${border_strong};
        selection-background-color: ${accent};
        selection-color: ${on_accent};
        outline: none;
    }

    QCheckBox { background: transparent; spacing: 7px; }
    QCheckBox::indicator {
        width: 16px; height: 16px;
        border: 1px solid ${border_strong};
        border-radius: ${radius_sm}px;
        background: ${field};
    }
    QCheckBox::indicator:hover { border-color: ${accent}; }
    QCheckBox::indicator:checked { background: ${accent}; border-color: ${accent}; }
    QCheckBox::indicator:disabled { border-color: ${field}; }

    QRadioButton { background: transparent; spacing: 7px; }
    QRadioButton::indicator {
        width: 14px; height: 14px;
        border: 1px solid ${border_strong};
        border-radius: 8px;
        background: ${field};
    }
    QRadioButton::indicator:hover { border-color: ${accent}; }
    QRadioButton::indicator:checked {
        /* anel de acento com miolo claro; 8 + 2*4 de borda = os mesmos 16px do desmarcado */
        width: 8px; height: 8px;
        border: 4px solid ${accent};
        border-radius: 8px;
        background: ${on_accent};
    }
    QRadioButton::indicator:disabled { border-color: ${field}; }

    QGroupBox {
        background: transparent;
        border: 1px solid ${border};
        border-radius: ${radius}px;
        margin-top: 14px;
        padding: 10px 8px 6px 8px;
    }
    QGroupBox::title {
        subcontrol-origin: margin;
        left: 10px;
        padding: 0 4px;
        color: ${muted};
    }

    QTabWidget::pane { border: 1px solid ${border}; border-radius: ${radius}px; top: -1px; }
    QTabBar { background: transparent; }
    QTabBar::tab {
        background: ${surface};
        color: ${muted};
        border: 1px solid ${border};
        border-bottom: none;
        border-top-left-radius: ${radius_sm}px;
        border-top-right-radius: ${radius_sm}px;
        padding: 6px 14px;
        margin-right: 2px;
    }
    QTabBar::tab:selected { background: ${field}; color: ${text}; }
    QTabBar::tab:hover { color: ${text}; }

    QProgressBar {
        background: ${field};
        border: 1px solid ${border};
        border-radius: ${radius_sm}px;
        text-align: center;
        color: ${text};
    }
    QProgressBar::chunk { background: ${accent}; border-radius: ${radius_sm}px; }

    QTreeWidget, QTreeView {
        background: ${field};
        color: ${text};
        border: 1px solid ${border};
        border-radius: ${radius_sm}px;
        outline: none;
    }
    QTreeWidget::item { padding: 3px 2px; }
    QTreeWidget::item:selected, QTreeView::item:selected { background: ${accent}; color: ${on_accent}; }
    QTreeWidget::item:hover, QTreeView::item:hover { background: ${surface}; }
    /* selecionada E sob o mouse: sem esta regra o :hover (surface, quase o fundo)
       vence o :selected e a linha "perde" a seleção no Shift+clique da grade */
    QTreeWidget::item:selected:hover, QTreeView::item:selected:hover {
        background: ${accent_hover}; color: ${on_accent};
    }
    /* checkbox das grades (coluna "Lançado" dos apontamentos) desenhado pelo
       tema: no macOS 27 o estilo nativo do Qt parou de desenhar o checkbox de
       item de lista/árvore (o QCheckBox avulso segue normal) e a coluna sumia */
    QTreeView::indicator {
        width: 14px; height: 14px;
        border: 1px solid ${border_strong};
        border-radius: ${radius_sm}px;
        background: ${field};
    }
    QTreeView::indicator:hover { border-color: ${accent}; }
    QTreeView::indicator:checked {
        background: ${accent}; border-color: ${accent};
        image: url(${checked});
    }
    QTreeView::indicator:indeterminate {
        background: ${accent}; border-color: ${accent};
        image: url(${partial});
    }

    QSplitter::handle { background: ${border}; }
    QSplitter::handle:horizontal { width: 4px; }
    QSplitter::handle:vertical { height: 4px; }

    QCalendarWidget QWidget { alternate-background-color: ${surface}; }
    QCalendarWidget #qt_calendar_navigationbar { background: ${surface}; }
    QCalendarWidget QToolButton {
        color: ${text}; background: transparent; border: none;
        padding: 4px 10px; border-radius: ${radius_sm}px;
    }
    QCalendarWidget QToolButton:hover { background: ${border}; }
    QCalendarWidget QToolButton::menu-indicator { image: none; }
    QCalendarWidget QMenu { background: ${overlay}; color: ${text}; }
    QCalendarWidget QSpinBox { background: ${field}; color: ${text}; border: 1px solid ${border}; }
    QCalendarWidget QAbstractItemView:enabled {
        background: ${field}; color: ${text};
        selection-background-color: ${accent}; selection-color: ${on_accent};
        outline: none;
    }
    QCalendarWidget QAbstractItemView:disabled { color: ${faint}; }

    QMenu {
        background-color: ${overlay};
        color: ${text};
        border: 1px solid ${border_strong};
        padding: 4px;
    }
    QMenu::item { padding: 5px 24px 5px 12px; border-radius: ${radius_sm}px; }
    QMenu::item:selected { background-color: ${accent}; color: ${on_accent}; }
    QMenu::item:disabled { color: ${faint}; }
    QMenu::separator { height: 1px; background: ${border}; margin: 4px 8px; }
    )QSS";
    size_t begin = 0;
    std::string result;
    result.reserve(source.size());
    while (true) {
        auto open = source.find("${", begin);
        result.append(source, begin, open - begin);
        if (open == std::string::npos) break;
        auto end = source.find('}', open + 2);
        if (end == std::string::npos) throw std::logic_error("token QSS incompleto");
        result += tokens.at(source.substr(open+2, end-open-2));
        begin = end+1;
    }
    return result;
}

struct Screen {
    long long x, y, width, height;
};

inline std::pair<long long,long long> closest_screen(const std::vector<Screen>& screens,
        long long x, long long y, int width, int height) {
    auto best = std::numeric_limits<long long>::max();
    std::pair<long long,long long> result{x,y};
    for (const auto& g : screens) {
        auto cx = std::min(std::max(x, g.x), g.x + g.width - width);
        auto cy = std::min(std::max(y, g.y), g.y + g.height - height);
        auto distance = std::abs(cx-x) + std::abs(cy-y);
        if (distance < best) {
            result = {cx,cy};
            best = distance;
        }
    }
    return result;
}

struct Entry {
    std::string day, start, end;
};

inline std::vector<std::pair<int,int>> conflicts(const std::vector<Entry>& rows) {
    std::vector<std::pair<int,int>> result;
    for (int i = 0; i < int(rows.size()); ++i) {
        const auto& a = rows[i];
        for (int j = i+1; j < int(rows.size()); ++j) {
            const auto& b = rows[j];
            if (a.day == b.day && a.start < b.end && b.start < a.end)
                result.emplace_back(i,j);
        }
    }
    return result;
}

constexpr int last_minute = 1439;

inline int round_minutes(int minutes, long long step, int direction) {
    if (step <= 0) return minutes;
    auto rest = minutes % step;
    auto down = minutes - rest;
    if (rest && (direction > 0 || (direction == 0 && 2*rest >= step)))
        return int(std::min<long long>(down+step, last_minute));
    return int(down);
}

inline std::pair<int,int> suggest(int start, int end, bool crossed, double elapsed,
        double recorded, double minimum, long long step) {
    if (elapsed <= 0 || (recorded ? recorded : elapsed) < minimum * 60) return {-1,-1};
    int a = round_minutes(start,step,0);
    int b = crossed ? last_minute : round_minutes(end,step,0);
    if (a >= last_minute) return {-1,-1};
    if (b <= a) b = a + int(std::clamp<long long>(step, 1, last_minute-a));
    return {a,b};
}
}
