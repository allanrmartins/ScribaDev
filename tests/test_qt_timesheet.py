"""Smoke offscreen da janela de Apontamentos (#118/#124).

Constrói a TimesheetWindow sem app real (cfg=None -> coleta é no-op, não toca
banco), e exercita o fluxo com banco isolado em tempdir: render das 4 abas,
badges de contagem, aceitar sugestão, marcar apontado na fila, entrada rápida
e restyle_theme a partir do cache. IO roda inline (determinístico) via um
refresh guardado por flag - o __init__ dispara refresh antes do banco existir.

Roda sem display:  QT_QPA_PLATFORM=offscreen python -m unittest
"""

import importlib.util
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

try:
    from PySide6.QtWidgets import QDialog
except ImportError:  # sem o extra 'qt': a classe inteira é pulada
    QDialog = None
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

_HAS_PYSIDE = importlib.util.find_spec("PySide6") is not None

from scriba import timesheet_db as tsdb  # noqa: E402
from scriba import util  # noqa: E402


class _FakeApp:
    def __init__(self, cfg=None):
        self.cfg = cfg
        self.toasts = []

    def ui(self, fn):  # síncrono: collect->render determinístico nos testes
        fn()

    def _toast(self, *a):
        self.toasts.append(a)


def _cfg(tmp: Path) -> SimpleNamespace:
    return SimpleNamespace(
        timesheet=SimpleNamespace(enabled=True, suggest=True, round_minutes=15,
                                  min_meeting_minutes=10, default_client="",
                                  db_path="", export_dir="", backup_dir=""),
        output=SimpleNamespace(resolved_recordings_dir=lambda: tmp / "rec"),
    )


@unittest.skipUnless(_HAS_PYSIDE, "PySide6 não instalado (extra 'qt')")
class TimesheetWindowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from PySide6.QtWidgets import QApplication

        cls.qapp = QApplication.instance() or QApplication([])

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="scriba_tsui_"))
        self._app0, self._logs0, self._db0 = util.APP_DIR, util.LOGS_DIR, tsdb.DB_PATH
        util.APP_DIR = self.tmp / "app"
        util.LOGS_DIR = util.APP_DIR / "logs"
        # DB_PATH fica None: o apply_config da janela (db_path vazio) reseta para
        # None de qualquer forma — o isolamento aqui é via APP_DIR, como no app real
        tsdb.DB_PATH = None

    def tearDown(self):
        util.APP_DIR, util.LOGS_DIR, tsdb.DB_PATH = self._app0, self._logs0, self._db0
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _window(self, app):
        """Janela com refresh GUARDADO: o do __init__ é no-op; depois roda inline."""
        from scriba.qt.timesheet_ui import TimesheetWindow

        class _Win(TimesheetWindow):
            def refresh(self):
                if getattr(self, "_ready", False):
                    self._collect()

        win = _Win(app)
        win._inline_bg = True
        return win

    # -- smoke sem app real ----------------------------------------------------
    def test_constroi_sem_app_real_e_x_esconde(self):
        win = self._window(_FakeApp(cfg=None))
        self.assertEqual(win._tabs.count(), 4)
        win._ready = True
        win.refresh()  # cfg=None: no-op, sem tocar banco
        self.assertFalse(tsdb._db_path().exists())
        win.show()
        self.assertTrue(win.isVisible())
        win.close()
        self.assertFalse(win.isVisible())  # X esconde, não fecha

    # -- fluxo com banco isolado -------------------------------------------------
    def _seed(self):
        cid = tsdb.add_client("Vetra")
        tsdb.add_project(cid, "123456")
        eid = tsdb.add_entry(work_date="2026-07-13", start_time="08:00",
                             end_time="13:00", client_id=cid, description="manha")
        tsdb.upsert_suggestion({
            "work_date": "2026-07-13", "start_time": "14:00", "end_time": "15:00",
            "client_text": "Cliente Novo", "description": "call sugerida",
            "meeting_started_at": "2026-07-13T14:00:00"})
        tsdb.add_entry(work_date="2026-07-14", start_time="09:00", end_time="10:00",
                       client_text="Delta Peças", project_text="MM03",
                       description="dia seguinte")
        return cid, eid

    def _data_window(self):
        fake = _FakeApp(cfg=None)
        win = self._window(fake)
        fake.cfg = _cfg(self.tmp)
        win._ready = True
        win._month = "2026-07"
        win.refresh()
        return win

    def test_render_abas_e_badges(self):
        self._seed()
        win = self._data_window()
        # grade em ordem DECRESCENTE de dia (o hoje no topo): 14/07 antes de 13/07
        self.assertEqual(win._tree.topLevelItemCount(), 2)
        self.assertIn("14/07", win._tree.topLevelItem(0).text(0))
        self.assertEqual(win._tree.topLevelItem(1).childCount(), 2)
        self.assertIn("total 6:00", win._footer.text())
        self.assertIn("sugestões 1:00", win._footer.text())
        self.assertEqual(win._tabs.tabText(1), "Sugestões (1)")
        self.assertEqual(win._tabs.tabText(2), "A lançar (2)")
        # cadastro: cliente na lista e projeto no detalhe
        self.assertEqual(win._reg_list.count(), 1)
        self.assertEqual(win._proj_list.count(), 1)

    def test_checkbox_lancado_por_linha(self):
        """A coluna 'Lançado' é a coluna J (SIM/NÃO) da planilha - e numa
        SUGESTÃO, marcar = confirmar E lançar num gesto só."""
        from PySide6.QtCore import Qt

        self._seed()
        win = self._data_window()
        day13 = win._tree.topLevelItem(1)
        confirmed = next(day13.child(i) for i in range(day13.childCount())
                         if win._entry_items[day13.child(i)]["status"] == "confirmed")
        self.assertEqual(confirmed.checkState(6), Qt.Unchecked)
        confirmed.setCheckState(6, Qt.Checked)
        # a mutação é diferida (singleShot 0) para fora da pilha do setCheckState
        # - o refresh inline aqui destruiria o item AINDA EM USO (use-after-free
        # que segfaultava a suíte); processEvents dispara o timer com segurança
        self.qapp.processEvents()
        self.assertEqual(len(tsdb.list_entries(status="confirmed", posted=True)), 1)
        # sugestão TEM checkbox agora: marcar consolida (confirma + lança)
        day13 = win._tree.topLevelItem(1)   # itens recriados pelo refresh
        sug = next(day13.child(i) for i in range(day13.childCount())
                   if win._entry_items[day13.child(i)]["status"] == "suggested")
        sug.setCheckState(6, Qt.Checked)
        self.qapp.processEvents()
        self.assertEqual(len(tsdb.list_entries(status="suggested")), 0)
        self.assertEqual(len(tsdb.list_entries(status="confirmed", posted=True)), 2)

    def test_linha_lancada_fica_apagada(self):
        """Linha com 'Lançado' marcado 'apaga' (tom muted do tema) p/ as não
        lançadas saltarem aos olhos; as não lançadas seguem na cor normal."""
        from PySide6.QtCore import Qt
        from PySide6.QtGui import QColor

        from scriba.qt import theme

        self._seed()
        win = self._data_window()
        muted = QColor(theme.active().muted)
        day13 = win._tree.topLevelItem(1)
        confirmed = next(day13.child(i) for i in range(day13.childCount())
                         if win._entry_items[day13.child(i)]["status"] == "confirmed")
        self.assertNotEqual(confirmed.foreground(4).color(), muted)
        confirmed.setCheckState(6, Qt.Checked)
        self.qapp.processEvents()
        day13 = win._tree.topLevelItem(1)   # itens recriados pelo refresh
        posted = next(day13.child(i) for i in range(day13.childCount())
                      if win._entry_items[day13.child(i)]["posted"])
        for col in range(posted.columnCount()):
            self.assertEqual(posted.foreground(col).color(), muted)
        # linha não lançada (do outro dia) segue na cor normal
        other = win._tree.topLevelItem(0).child(0)
        self.assertNotEqual(other.foreground(4).color(), muted)

    def test_checkbox_do_dia_consolida(self):
        """Marcar o DIA consolida tudo (sugestão confirma+lança); desmarcar só
        tira o 'lançado' dos confirmados."""
        from PySide6.QtCore import Qt

        self._seed()
        win = self._data_window()
        day13 = win._tree.topLevelItem(1)
        self.assertIn(day13, win._day_items)
        self.assertEqual(day13.checkState(6), Qt.Unchecked)
        day13.setCheckState(6, Qt.Checked)
        self.qapp.processEvents()
        rows = tsdb.list_entries(day="2026-07-13")
        self.assertTrue(all(r["status"] == "confirmed" and r["posted"] for r in rows))
        # desmarca o dia: continuam confirmados, só saem do 'lançado'
        day13 = win._tree.topLevelItem(1)
        self.assertEqual(day13.checkState(6), Qt.Checked)
        day13.setCheckState(6, Qt.Unchecked)
        self.qapp.processEvents()
        rows = tsdb.list_entries(day="2026-07-13")
        self.assertTrue(all(r["status"] == "confirmed" and not r["posted"] for r in rows))

    def test_sugestao_do_claude_origem_os_e_botao_reuniao(self):
        self._seed()
        tsdb.upsert_source_suggestion({
            "source_key": "claude:Vetra/GAP:2026-07-15:0800", "work_date": "2026-07-15",
            "start_time": "08:00", "end_time": "10:00", "client_text": "Vetra",
            "description": "bloco do Claude"}, origin="claude")
        win = self._data_window()
        rows = {win._sug_tree.topLevelItem(i).text(6): win._sug_tree.topLevelItem(i)
                for i in range(win._sug_tree.topLevelItemCount())}
        claude, call = rows["bloco do Claude"], rows["call sugerida"]
        self.assertEqual((claude.text(3), claude.text(5)), ("Claude", "? sem OS"))
        self.assertEqual(call.text(3), "Call")
        win._sug_tree.setCurrentItem(claude)
        self.assertFalse(win._b_open.isEnabled())   # bloco do Claude não tem reunião
        win._sug_tree.setCurrentItem(call)
        self.assertTrue(win._b_open.isEnabled())

    def test_aceitar_sugestao(self):
        self._seed()
        win = self._data_window()
        win._sug_tree.setCurrentItem(win._sug_tree.topLevelItem(0))
        win._sug_accept()
        self.assertEqual(win._tabs.tabText(1), "Sugestões")
        self.assertEqual(len(tsdb.list_entries(status="suggested")), 0)
        self.assertEqual(len(tsdb.list_entries(status="confirmed")), 3)

    def test_fila_marcar_apontado(self):
        from PySide6.QtCore import Qt

        self._seed()
        win = self._data_window()
        node = win._queue_tree.topLevelItem(0)   # dias desc: 14/07 primeiro
        self.assertIn("14/07", node.text(0))
        node.child(0).setCheckState(0, Qt.Checked)
        win._queue_mark()
        self.assertEqual(win._tabs.tabText(2), "A lançar (1)")  # sobrou o dia 13
        rows = tsdb.list_entries(status="confirmed", posted=True)
        self.assertEqual(len(rows), 1)

    def test_novo_apontamento_via_dialogo(self):
        """Lançamento manual SEMPRE pelo pop-up completo (a barra rápida saiu)."""
        from scriba.qt.timesheet_ui import _EntryDialog

        self._seed()
        win = self._data_window()
        # diálogo em modo NOVO: título próprio, horários vazios (obrigam
        # preenchimento correto) e combo com cadastro + nomes crus
        defaults = dict(work_date="2026-07-15", start_time="", end_time="",
                        client_name=None, client_text="Vetra", project_code=None,
                        project_text="", description="", overtime=0, location="")
        dlg = _EntryDialog(win, None, win._data, defaults=defaults)
        self.assertEqual(dlg.windowTitle(), "Novo apontamento")
        self.assertEqual(dlg._time_rows[0][0].hhmm(), "")  # início vazio: obriga preencher
        self.assertEqual(dlg._client.currentText(), "Vetra")
        names = [dlg._client.itemText(i) for i in range(dlg._client.count())]
        self.assertIn("Cliente Novo", names)
        self.assertIn("Delta Peças", names)
        # inteligência: o projeto mais recente do cliente já vem PREENCHIDO,
        # e trocar o cliente troca o projeto junto (histórico, não só cadastro)
        self.assertEqual(dlg._project.currentText(), "123456")
        dlg._client.setCurrentText("Delta Peças")
        self.assertEqual(dlg._project.currentText(), "MM03")
        self.assertIn("dia seguinte", dlg._desc_model.stringList())
        # diálogo sem aperto: descrição multi-linha (~240 chars) e largura mínima;
        # quebras de linha normalizam para espaço no save
        self.assertGreaterEqual(dlg.minimumWidth(), 560)
        dlg._desc.setPlainText("analise de programas z\ne leitura de emails")
        self.assertEqual(dlg.fields()["description"],
                         "analise de programas z e leitura de emails")
        # lançamento FRACIONADO: [+] adiciona bloco, [-] remove; cada bloco no fields
        self.assertEqual(len(dlg._time_rows), 1)
        dlg._add_time_row()
        self.assertEqual(len(dlg._time_rows), 2)
        dlg._time_rows[0][0].setText("08:00")
        dlg._time_rows[0][1].setText("13:00")
        dlg._time_rows[1][0].setText("14:00")
        dlg._time_rows[1][1].setText("17:00")
        self.assertEqual(dlg.fields()["blocks"], [("08:00", "13:00"), ("14:00", "17:00")])
        dlg._remove_time_row(dlg._time_rows[1][2])
        self.assertEqual(dlg.fields()["blocks"], [("08:00", "13:00")])
        # persistência: um apontamento POR BLOCO (manhã e tarde, almoço no meio)
        win._save_entry_fields({
            "work_date": "2026-07-15",
            "blocks": [("08:00", "13:00"), ("14:00", "17:00")],
            "_client": "Vetra", "_project": "123456",
            "description": "testes unitarios", "overtime": False, "location": ""})
        rows = tsdb.list_entries(day="2026-07-15")
        self.assertEqual(len(rows), 2)
        self.assertEqual([r["minutes"] for r in rows], [300, 180])
        self.assertTrue(all(r["client_name"] == "Vetra" and
                            r["project_code"] == "123456" for r in rows))

    def test_editar_fracionando_um_bloco(self):
        """Editar com blocos extras: o 1º atualiza o registro, os demais viram
        apontamentos novos (ex.: tirar o almoço de uma sugestão 08:00-17:00)."""
        self._seed()
        win = self._data_window()
        alvo = tsdb.list_entries(day="2026-07-13", status="confirmed")[0]
        win._save_entry_fields({
            "work_date": "2026-07-13",
            "blocks": [("08:00", "12:00"), ("13:00", "17:00")],
            "_client": "Vetra", "_project": "123456",
            "description": "manha", "overtime": False, "location": ""},
            entry_id=alvo["id"], accept_after=False)
        rows = tsdb.list_entries(day="2026-07-13", status="confirmed")
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0]["id"], alvo["id"])          # 1º bloco atualizou
        self.assertEqual(rows[0]["start_time"], "08:00")
        self.assertEqual(rows[0]["end_time"], "12:00")
        self.assertEqual(rows[1]["start_time"], "13:00")     # extra virou novo
        self.assertEqual(rows[1]["origin"], "manual")

    def test_editar_e_aceitar_preenche_projeto(self):
        """'Editar e aceitar' de sugestão sem projeto: o projeto mais recente
        do cliente vem preenchido também na EDIÇÃO (mesma inteligência do modo
        novo); projeto salvo ou digitado pelo usuário nunca é sobrescrito."""
        from scriba.qt.timesheet_ui import _EntryDialog

        self._seed()
        win = self._data_window()
        sug = win._sug_items[win._sug_tree.topLevelItem(0)]
        dlg = _EntryDialog(win, sug, win._data)
        self.assertEqual(dlg.windowTitle(), "Editar apontamento")
        # cliente da sugestão sem histórico de projeto: campo fica vazio...
        self.assertEqual(dlg._project.currentText(), "")
        # ...e corrigir o cliente para um conhecido puxa o projeto do histórico
        dlg._client.setCurrentText("Vetra")
        self.assertEqual(dlg._project.currentText(), "123456")
        # apontamento com projeto salvo abre intocado; texto do usuário idem
        delta = tsdb.list_entries(day="2026-07-14")[0]
        dlg2 = _EntryDialog(win, delta, win._data)
        self.assertEqual(dlg2._project.currentText(), "MM03")
        dlg2._project.setCurrentText("ZMANUAL")
        dlg2._client.setCurrentText("Vetra")
        self.assertEqual(dlg2._project.currentText(), "ZMANUAL")

    def test_defaults_do_novo_apontamento(self):
        """Emenda no dia: início = fim do último apontamento de HOJE; cliente =
        último usado (o apontamento manual não depende de call)."""
        from datetime import date

        self._seed()
        today = date.today().isoformat()
        tsdb.add_entry(work_date=today, start_time="08:00", end_time="10:15",
                       client_text="Doceva", description="analise programas z")
        win = self._data_window()
        win._month = today[:7]
        win.refresh()
        d = win._new_entry_defaults()
        self.assertEqual(d["work_date"], today)
        self.assertEqual(d["start_time"], "10:15")
        self.assertTrue(d["end_time"] == "" or d["end_time"] > "10:15")
        self.assertEqual(d["client_text"], "Doceva")

    def test_coluna_extra_flag_proprio(self):
        """Hora extra é COLUNA própria (flag "extra" destacado), não mais
        concatenada na descrição - na grade e na fila A lançar."""
        cid, _eid = self._seed()
        tsdb.add_entry(work_date="2026-07-13", start_time="18:00", end_time="19:00",
                       client_id=cid, description="plantao faturamento", overtime=True)
        win = self._data_window()
        self.assertEqual(win._tree.columnCount(), 7)
        self.assertEqual(win._tree.headerItem().text(5), "Extra")
        self.assertEqual(win._tree.headerItem().text(6), "Lançado")
        day13 = win._tree.topLevelItem(1)
        rows = {win._entry_items[day13.child(i)]["start_time"]: day13.child(i)
                for i in range(day13.childCount())}
        self.assertEqual(rows["18:00"].text(5), "extra")
        self.assertNotIn("(extra)", rows["18:00"].text(4))   # descrição limpa
        self.assertEqual(rows["08:00"].text(5), "")          # sem extra: vazio
        # fila A lançar: mesma coluna, mesmo flag
        self.assertEqual(win._queue_tree.headerItem().text(5), "Extra")
        node13 = next(win._queue_tree.topLevelItem(i) for i in
                      range(win._queue_tree.topLevelItemCount())
                      if "13/07" in win._queue_tree.topLevelItem(i).text(0))
        texts = [node13.child(i).text(5) for i in range(node13.childCount())]
        self.assertIn("extra", texts)

    def test_coluna_extra_mostra_horas_a_compensar(self):
        """Horas a compensar dividem a coluna "Extra" (as flags se excluem):
        flag "compensar" destacado na grade e na fila A lançar."""
        cid, _eid = self._seed()
        tsdb.add_entry(work_date="2026-07-13", start_time="19:00", end_time="21:00",
                       client_id=cid, description="virada de release", comp_time=True)
        win = self._data_window()
        day13 = win._tree.topLevelItem(1)
        rows = {win._entry_items[day13.child(i)]["start_time"]: day13.child(i)
                for i in range(day13.childCount())}
        self.assertEqual(rows["19:00"].text(5), "compensar")
        self.assertTrue(rows["19:00"].font(5).bold())
        self.assertEqual(rows["08:00"].text(5), "")
        node13 = next(win._queue_tree.topLevelItem(i) for i in
                      range(win._queue_tree.topLevelItemCount())
                      if "13/07" in win._queue_tree.topLevelItem(i).text(0))
        texts = [node13.child(i).text(5) for i in range(node13.childCount())]
        self.assertIn("compensar", texts)

    def test_dialogo_extra_e_compensar_se_excluem(self):
        """No diálogo, "hora extra" e "horas a compensar" ficam lado a lado e
        marcar uma desmarca a outra; fields() leva comp_time ao banco."""
        from scriba.qt.timesheet_ui import _EntryDialog

        cid, _eid = self._seed()
        tsdb.add_entry(work_date="2026-07-13", start_time="19:00", end_time="21:00",
                       client_id=cid, description="virada de release", comp_time=True)
        win = self._data_window()
        entry = next(e for e in win._data["entries"] if e["start_time"] == "19:00")
        dlg = _EntryDialog(win, entry, win._data)
        self.assertEqual(dlg._comp.text(), "horas a compensar")
        self.assertTrue(dlg._comp.isChecked())
        self.assertFalse(dlg._extra.isChecked())
        dlg._extra.setChecked(True)
        self.assertFalse(dlg._comp.isChecked())
        dlg._comp.setChecked(True)
        self.assertFalse(dlg._extra.isChecked())
        f = dlg.fields()
        self.assertEqual((f["overtime"], f["comp_time"]), (False, True))
        dlg.close()

    def test_agrupar_extra_vence_compensar(self):
        """Agrupar: a compensar se qualquer um for, mas extra vence (exclusivas)."""
        from scriba.qt.timesheet_ui import _merge_entries

        base = {"work_date": "2026-07-20", "end_time": "", "description": "",
                "client_name": None, "client_text": "", "project_code": None,
                "project_text": "", "location": ""}
        a = dict(base, start_time="18:00", end_time="19:00", overtime=0, comp_time=1)
        b = dict(base, start_time="19:00", end_time="20:00", overtime=0, comp_time=0)
        c = dict(base, start_time="20:00", end_time="21:00", overtime=1, comp_time=0)
        m = _merge_entries([a, b])
        self.assertEqual((m["overtime"], m["comp_time"]), (0, 1))
        m = _merge_entries([a, b, c])
        self.assertEqual((m["overtime"], m["comp_time"]), (1, 0))

    def test_agrupar_sugestoes_num_apontamento(self):
        """Agrupar: N sugestões fragmentadas do dia viram UM apontamento -
        horário min→max, descrições concatenadas (dedupe), extra se qualquer
        um; no aplicar, o mais cedo vira o definitivo confirmado e o resto
        vira tombstone (reunião) ou é apagado (manual)."""
        from scriba.qt.timesheet_ui import _merge_entries

        cid = tsdb.add_client("Vetra")
        tsdb.add_project(cid, "123456")
        for start, end, desc, key in (
                ("08:00", "10:00", "Reforma tributária NF-e", "2026-07-20T08:00:00"),
                ("10:00", "10:30", "Status Report", "2026-07-20T10:00:00"),
                ("10:30", "11:00", "Debug BAdI fiscal", "2026-07-20T10:30:00"),
                ("10:30", "11:00", "debug badi fiscal", "2026-07-20T10:31:00")):
            tsdb.upsert_suggestion({
                "work_date": "2026-07-20", "start_time": start, "end_time": end,
                "client_id": cid, "description": desc, "meeting_started_at": key})
        win = self._data_window()
        sel = tsdb.list_entries(status="suggested")
        self.assertEqual(len(sel), 4)
        merged = _merge_entries(sel)
        self.assertEqual((merged["start_time"], merged["end_time"]), ("08:00", "11:00"))
        # concatenação na ordem do dia, com dedupe sem caixa (a repetida cai)
        self.assertEqual(merged["description"],
                         "Reforma tributária NF-e; Status Report; Debug BAdI fiscal")
        self.assertEqual(merged["overtime"], 0)
        self.assertEqual(merged["client_name"], "Vetra")
        # aplicar (o que o Salvar do diálogo dispara): 1 confirmado, 3 tombstones
        win._apply_group({
            "work_date": "2026-07-20", "blocks": [("08:00", "11:00")],
            "_client": "Vetra", "_project": "123456",
            "description": merged["description"], "overtime": False, "location": ""},
            sel[0], sel[1:])
        self.assertEqual(tsdb.list_entries(status="suggested"), [])
        rows = tsdb.list_entries(day="2026-07-20", status="confirmed")
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["id"], sel[0]["id"])
        self.assertEqual((rows[0]["start_time"], rows[0]["end_time"]), ("08:00", "11:00"))
        self.assertEqual(rows[0]["project_code"], "123456")
        # tombstones seguram o reprocesso: meeting_started_at preservado
        dead = tsdb.list_entries(day="2026-07-20", status="discarded")
        self.assertEqual(len(dead), 3)
        self.assertTrue(all(d["meeting_started_at"] for d in dead))
        # guarda: com menos de 2 selecionados o agrupar é no-op silencioso
        # (não abre diálogo nem toca no banco)
        win._group_entries(rows)
        self.assertEqual(len(tsdb.list_entries(day="2026-07-20", status="confirmed")), 1)

    # -- revisão out/2026: hora, exclusão em lote, mistura de clientes e OS ------
    def _dialog(self, win, entry=None, **kw):
        from scriba.qt.timesheet_ui import _EntryDialog

        defaults = dict(work_date="2026-07-15", start_time="", end_time="",
                        client_name=None, client_text="", project_code=None,
                        project_text="", description="", overtime=0, location="")
        defaults.update(kw)
        return _EntryDialog(win, entry, win._data, defaults=None if entry else defaults,
                            exclude_ids={entry["id"]} if entry else None)

    def test_hora_mascara_fixa_e_digitar_substitui(self):
        """Bug real: clicar no fim de "15:15" e digitar "12:15" gravava 15:15
        (a máscara antiga guardava os 4 PRIMEIROS dígitos). Agora o ':' é fixo
        e o clique que entra no campo seleciona tudo: digitar substitui."""
        from PySide6.QtCore import QPoint, Qt
        from PySide6.QtTest import QTest

        self._seed()
        win = self._data_window()
        dlg = self._dialog(win, client_text="Vetra", start_time="08:00", end_time="15:15")
        dlg.show()
        start, end = dlg._time_rows[0][0], dlg._time_rows[0][1]
        dlg._add_time_row()
        self.assertEqual(dlg._time_rows[1][0].displayText(), "__:__")   # ':' sempre visível
        self.assertEqual(dlg._time_rows[1][0].hhmm(), "")
        start.setFocus()
        self.qapp.processEvents()
        # clique no FIM do campo de fim (onde o cursor ia parar) e digita por cima
        QTest.mouseClick(end, Qt.LeftButton, pos=QPoint(end.width() - 4, end.height() // 2))
        QTest.keyClicks(end, "1215")
        self.assertEqual(end.hhmm(), "12:15")
        # Tab também seleciona tudo
        QTest.keyClick(end, Qt.Key_Backtab)
        self.qapp.processEvents()
        if start.hasFocus():   # foco offscreen pode não andar; o clique acima é o essencial
            QTest.keyClicks(start, "0815")
            self.assertEqual(start.hhmm(), "08:15")
        dlg.close()

    def test_salvar_valida_fim_e_blocos(self):
        from unittest import mock

        self._seed()
        win = self._data_window()
        dlg = self._dialog(win, client_text="Vetra", start_time="14:00", end_time="13:00")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.warning") as warn:
            dlg._validate_accept()
        self.assertIn("deve ser depois", warn.call_args[0][2])
        self.assertNotEqual(dlg.result(), QDialog.Accepted)
        dlg._time_rows[0][1].setText("16:00")
        dlg._add_time_row("15:00", "17:00")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.warning") as warn:
            dlg._validate_accept()
        self.assertIn("se sobrepõem", warn.call_args[0][2])
        # hora incompleta na máscara: "9" → "9:", "081" → "08:1" (o strptime
        # aceitaria "08:1" e "8:30" - e "8:30" < "10:00" falha como texto)
        for typed in ("9", "081", "8_30"):
            dlg._time_rows[1][0].setText(typed)
            with mock.patch("scriba.qt.timesheet_ui.QMessageBox.warning") as warn:
                dlg._validate_accept()
            self.assertIn("HH:MM", warn.call_args[0][2], typed)

    def test_salvar_avisa_sobreposicao_com_o_dia(self):
        from unittest import mock

        self._seed()   # 13/07 08:00-13:00 confirmado (Vetra)
        win = self._data_window()
        dlg = self._dialog(win, work_date="2026-07-13", client_text="Vetra",
                           start_time="12:00", end_time="14:00")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=mock.Mock()) as ask:
            dlg._validate_accept()
        self.assertIn("08:00-13:00", ask.call_args[0][2])
        # editar o PRÓPRIO apontamento não conta como sobreposição
        own = tsdb.list_entries(day="2026-07-13", status="confirmed")[0]
        dlg2 = self._dialog(win, entry=own)
        dlg2._time_rows[0][1].setText("12:00")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question") as ask:
            dlg2._validate_accept()
        ask.assert_not_called()
        self.assertEqual(dlg2.result(), QDialog.Accepted)

    def test_os_segue_o_cliente(self):
        """Simpar com 3 OS: nada preenchido sozinho (adivinhar a mais recente
        lançava na OS errada). Delta com 1 OS: preenche. OS da Simpar digitada
        e cliente trocado para Delta: a OS da Simpar SAI. OS nova (de ninguém)
        digitada fica."""
        simpar = tsdb.add_client("Simpar")
        for code in ("100041", "20990", "21312"):
            tsdb.add_project(simpar, code)
        delta = tsdb.add_client("Delta")
        tsdb.add_project(delta, "OC 20933")
        win = self._data_window()
        dlg = self._dialog(win, client_text="Simpar")
        self.assertEqual(dlg._project.currentText(), "")
        self.assertEqual(sorted(dlg._project.itemText(i) for i in range(dlg._project.count())),
                         ["100041", "20990", "21312"])
        dlg._project.setCurrentText("21312")
        dlg._client.setCurrentText("Delta")
        self.assertEqual(dlg._project.currentText(), "20933")
        self.assertEqual([dlg._project.itemText(i) for i in range(dlg._project.count())],
                         ["20933"])
        dlg._project.setCurrentText("55555")       # OS nova
        dlg._client.setCurrentText("Simpar")
        self.assertEqual(dlg._project.currentText(), "55555")
        # redigitar o cliente letra a letra não apaga a OS no caminho
        dlg._project.setCurrentText("21312")
        for i in range(1, len("Simpar") + 1):
            dlg._client.setCurrentText("Simpar"[:i])
        self.assertEqual(dlg._project.currentText(), "21312")
        # OS desativada sai do combo e libera o preenchimento automático
        for p in tsdb.list_projects(simpar):
            if p["code"] != "21312":
                tsdb.set_project_active(p["id"], False)
        win.refresh()
        dlg2 = self._dialog(win, client_text="Simpar")
        self.assertEqual(dlg2._project.currentText(), "21312")

    def test_salvar_os_de_outro_cliente_e_cliente_novo(self):
        from unittest import mock

        from PySide6.QtWidgets import QMessageBox

        simpar = tsdb.add_client("Simpar")
        tsdb.add_project(simpar, "100041")
        tsdb.add_client("Delta")
        win = self._data_window()
        dlg = self._dialog(win, client_text="Delta", start_time="08:00", end_time="09:00")
        dlg._project.setCurrentText("100041")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=QMessageBox.No) as ask:
            dlg._validate_accept()
        self.assertIn("é de Simpar", ask.call_args[0][2])
        self.assertNotEqual(dlg.result(), QDialog.Accepted)
        # cliente fora do cadastro: pergunta; Sim cadastra e a OS vira dele
        dlg = self._dialog(win, client_text="La Moda", start_time="08:00", end_time="09:00")
        dlg._project.setCurrentText("OC 777")
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=QMessageBox.Yes) as ask:
            dlg._validate_accept()
        self.assertIn("não está no cadastro", ask.call_args[0][2])
        self.assertEqual(dlg.result(), QDialog.Accepted)
        win._save_entry_fields(dlg.fields())
        row = tsdb.list_entries(day="2026-07-15")[0]
        self.assertEqual((row["client_name"], row["project_code"]), ("La Moda", "777"))

    def test_excluir_varios_selecionados(self):
        """Bug real: a grade deixava selecionar vários mas o Excluir agia só na
        linha do clique. Agora a seleção inteira sai numa confirmação; o que
        veio de reunião é descartado (tombstone), o manual é apagado."""
        from unittest import mock

        from PySide6.QtWidgets import QMessageBox

        self._seed()
        win = self._data_window()
        day13 = win._tree.topLevelItem(1)
        for i in range(day13.childCount()):
            day13.child(i).setSelected(True)
        self.assertEqual(len(win._selected_entries()), 2)
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=QMessageBox.Yes) as ask:
            win._delete_selected()
        self.assertIn("2 apontamentos", ask.call_args[0][2])
        rows = tsdb.list_entries(day="2026-07-13")
        self.assertEqual([r["status"] for r in rows], ["discarded"])   # manual apagado
        # selecionar o DIA vale pelo dia inteiro
        win._tree.clearSelection()
        win._tree.topLevelItem(0).setSelected(True)
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=QMessageBox.Yes):
            win._delete_selected()
        self.assertEqual(tsdb.list_entries(day="2026-07-14"), [])

    def test_agrupar_recusa_clientes_ou_os_diferentes(self):
        from scriba.qt.timesheet_ui import _group_conflict

        base = dict(work_date="2026-07-20", client_name=None, client_text="",
                    project_code=None, project_text="")
        delta = dict(base, client_text="Delta")
        simpar = dict(base, client_name="Simpar", project_code="100041")
        self.assertIn("clientes diferentes", _group_conflict([delta, simpar]))
        self.assertIn("OS diferentes", _group_conflict(
            [simpar, dict(simpar, project_code=None, project_text="OC 21312")]))
        # sem cliente/sem OS pode entrar (herda e o diálogo mostra); grafias iguais
        self.assertIsNone(_group_conflict([simpar, base, dict(base, client_text="SIMPAR")]))
        self.assertIn("mesmo dia", _group_conflict([simpar, dict(simpar, work_date="2026-07-21")]))

    def test_dia_com_sugestao_sem_cliente_nao_consolida(self):
        from unittest import mock

        from PySide6.QtCore import Qt

        tsdb.add_entry(work_date="2026-07-13", start_time="08:00", end_time="09:00",
                       client_text="Vetra")
        tsdb.upsert_suggestion({
            "work_date": "2026-07-13", "start_time": "10:00", "end_time": "11:00",
            "description": "call sem cliente", "meeting_started_at": "2026-07-13T10:00:00"})
        win = self._data_window()
        day = win._tree.topLevelItem(0)
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.warning") as warn:
            day.setCheckState(6, Qt.Checked)
            self.qapp.processEvents()
        self.assertIn("sem cliente", warn.call_args[0][2])
        self.assertEqual(tsdb.list_entries(posted=True), [])
        self.assertEqual(win._tree.topLevelItem(0).checkState(6), Qt.Unchecked)

    def test_sobreposicao_marcada_na_grade(self):
        from PySide6.QtGui import QColor

        from scriba.qt import theme

        tsdb.add_entry(work_date="2026-07-13", start_time="08:00", end_time="10:45",
                       client_text="Delta")
        tsdb.add_entry(work_date="2026-07-13", start_time="10:00", end_time="15:15",
                       client_text="Simpar")
        tsdb.add_entry(work_date="2026-07-13", start_time="15:15", end_time="17:00",
                       client_text="Simpar")   # encosta, não sobrepõe
        win = self._data_window()
        day = win._tree.topLevelItem(0)
        red = QColor(theme.active().rec)
        marks = [day.child(i).foreground(0).color() == red for i in range(3)]
        self.assertEqual(marks, [True, True, False])
        self.assertIn("10:00-15:15", day.child(0).toolTip(0))

    def test_cadastrar_a_partir_do_historico(self):
        from unittest import mock

        from PySide6.QtWidgets import QMessageBox

        tsdb.add_entry(work_date="2026-07-13", start_time="08:00", end_time="09:00",
                       client_text="Simpar", project_text="OC 100041")
        win = self._data_window()
        with mock.patch("scriba.qt.timesheet_ui.QMessageBox.question",
                        return_value=QMessageBox.Yes) as ask:
            win._seed_registry()
        self.assertIn("Clientes novos: Simpar", ask.call_args[0][2])
        self.assertIn("Simpar 100041", ask.call_args[0][2])
        row = tsdb.list_entries()[0]
        self.assertEqual((row["client_name"], row["project_code"]), ("Simpar", "100041"))
        self.assertEqual(win._reg_list.count(), 1)

    def test_restyle_theme_re_renderiza_do_cache(self):
        self._seed()
        win = self._data_window()
        footer = win._footer.text()
        win.restyle_theme()
        self.assertEqual(win._footer.text(), footer)


if __name__ == "__main__":
    unittest.main(verbosity=2)
