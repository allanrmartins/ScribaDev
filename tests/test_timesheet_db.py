"""Testes do banco do apontamento de horas (épico #118, fundação #119).

Banco DURÁVEL (fonte da verdade) — validamos o contrato que o difere do índice:
migração incremental sem drop, abort em versão futura, dedupe por reunião
(upsert_suggestion), resolução de cliente por alias, totais, backup rotacionado
e a DORMÊNCIA (#126): importar o módulo não cria arquivo; o banco só nasce no
primeiro connect(). Tudo isolado em tempdir — nunca toca o timesheet.db real.

Roda sem dependências externas:  python -m unittest discover -s tests
"""

import shutil
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scriba import timesheet_db as tsdb  # noqa: E402
from scriba import util  # noqa: E402


class TimesheetDbTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="scriba_ts_"))
        self._app0, self._logs0, self._db0 = util.APP_DIR, util.LOGS_DIR, tsdb.DB_PATH
        util.APP_DIR = self.tmp / "app"
        util.LOGS_DIR = util.APP_DIR / "logs"
        tsdb.DB_PATH = self.tmp / "timesheet.db"

    def tearDown(self):
        util.APP_DIR, util.LOGS_DIR, tsdb.DB_PATH = self._app0, self._logs0, self._db0
        shutil.rmtree(self.tmp, ignore_errors=True)

    # -- helpers --------------------------------------------------------------
    def _entry(self, **kw):
        base = dict(work_date="2026-07-13", start_time="08:00", end_time="13:00")
        base.update(kw)
        return tsdb.add_entry(**base)

    def _suggestion(self, key="2026-07-13T14:00:00", **kw):
        rec = dict(work_date="2026-07-13", start_time="14:00", end_time="15:00",
                   client_text="Vetra", description="call reforma tributária",
                   meeting_folder="C:/temp/x", meeting_started_at=key)
        rec.update(kw)
        return tsdb.upsert_suggestion(rec)

    # -- dormência (#126) ------------------------------------------------------
    def test_dormencia_criacao_lazy(self):
        # importar o módulo (já feito no topo) não criou nada; nem backup cria
        self.assertFalse(tsdb.DB_PATH.exists())
        self.assertIsNone(tsdb.backup(self.tmp / "bk"))
        self.assertFalse(tsdb.DB_PATH.exists())
        self.assertFalse((self.tmp / "bk").exists())
        # o banco nasce no primeiro connect(), já na versão corrente
        tsdb.connect().close()
        self.assertTrue(tsdb.DB_PATH.exists())
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            self.assertEqual(c.execute("PRAGMA user_version").fetchone()[0],
                             tsdb.SCHEMA_VERSION)

    # -- schema / migrações ----------------------------------------------------
    def test_versao_futura_aborta_sem_tocar(self):
        tsdb.connect().close()
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            c.execute("PRAGMA user_version = 99")
        with self.assertRaises(RuntimeError):
            tsdb.connect()
        # arquivo intacto: versão preservada, tabelas ainda lá (nada de drop)
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            self.assertEqual(c.execute("PRAGMA user_version").fetchone()[0], 99)
            names = {r[0] for r in c.execute(
                "SELECT name FROM sqlite_master WHERE type='table'")}
        self.assertIn("entries", names)
        self.assertIn("clients", names)

    def test_migracoes_contiguas(self):
        # toda versão de 1..SCHEMA_VERSION tem migração (caminho incremental completo)
        self.assertEqual(set(tsdb._MIGRATIONS), set(range(1, tsdb.SCHEMA_VERSION + 1)))

    def test_migracao_v1_para_v2_preserva_e_backfilla(self):
        """Banco v1 REAL (DDL congelado) migra no connect(): dados preservados,
        alias_norm backfillado e redundância do MESMO cliente (mesma chave
        _fold) deduplicada - sem drop de nada (#125)."""
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            for ddl in tsdb._DDL_V1:
                c.execute(ddl)
            c.execute("PRAGMA user_version = 1")
            c.execute("INSERT INTO clients (id, name, created_at) "
                      "VALUES (1, 'Aurora', 'x')")
            for alias in ("aurórra", "aurorra", "aurorra sa"):
                c.execute("INSERT INTO client_aliases (client_id, alias) "
                          "VALUES (1, ?)", (alias,))
            c.execute("""INSERT INTO entries (work_date, start_time, end_time,
                             minutes, client_id, created_at, updated_at)
                         VALUES ('2026-07-01', '08:00', '09:00', 60, 1, 'x', 'x')""")
        tsdb.connect().close()  # migra v1 -> v2 -> atual
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            self.assertEqual(c.execute("PRAGMA user_version").fetchone()[0],
                             tsdb.SCHEMA_VERSION)
        self.assertEqual(len(tsdb.list_entries(day="2026-07-01")), 1)
        cid = tsdb.list_clients()[0]["id"]
        self.assertEqual(tsdb.resolve_client("AURÓRRA SA"), (cid, "Aurora"))
        aliases = tsdb.list_aliases(cid)
        self.assertEqual(len(aliases), 2)  # 'aurórra' + 'aurorra' viraram um só
        self.assertTrue(all(a["alias_norm"] for a in aliases))

    def test_resolve_acento_insensivel(self):
        """v2 (#125): "Áurora" resolve alias "aurora" e vice-versa; nome
        canônico, idempotência de cadastro e conflito de alias idem."""
        cid = tsdb.add_client("Áurora")
        aid = tsdb.add_alias(cid, "aurora farma")
        self.assertEqual(tsdb.resolve_client("aurora"), (cid, "Áurora"))
        self.assertEqual(tsdb.resolve_client("AURORA"), (cid, "Áurora"))
        self.assertEqual(tsdb.resolve_client("Áurora Fárma"), (cid, "Áurora"))
        self.assertEqual(tsdb.add_client("  aurora "), cid)      # não duplica
        self.assertEqual(tsdb.add_alias(cid, "ÁURORA FARMA"), aid)  # mesmo dono
        outro = tsdb.add_client("Delta Peças")
        with self.assertRaises(sqlite3.IntegrityError):
            tsdb.add_alias(outro, "áurora farma")  # equivalente de outro cliente

    # -- entries: CRUD + validação --------------------------------------------
    def test_add_entry_minutos_derivados_e_validacao(self):
        eid = self._entry()
        row = tsdb.list_entries(day="2026-07-13")[0]
        self.assertEqual(row["id"], eid)
        self.assertEqual(row["minutes"], 300)
        self.assertEqual(row["status"], "confirmed")
        with self.assertRaises(ValueError):
            self._entry(start_time="25:00")
        with self.assertRaises(ValueError):
            self._entry(end_time="08:00")  # fim == início
        with self.assertRaises(ValueError):
            self._entry(work_date="13/07/2026")
        with self.assertRaises(ValueError):
            self._entry(status="pendente")

    def test_update_recalcula_minutos_e_posted(self):
        eid = self._entry()
        self.assertTrue(tsdb.update_entry(eid, end_time="12:00"))
        row = tsdb.list_entries(day="2026-07-13")[0]
        self.assertEqual(row["minutes"], 240)
        # posted mantém posted_at coerente nos dois sentidos
        tsdb.update_entry(eid, posted=True)
        row = tsdb.list_entries(day="2026-07-13")[0]
        self.assertEqual(row["posted"], 1)
        self.assertIsNotNone(row["posted_at"])
        tsdb.update_entry(eid, posted=False)
        row = tsdb.list_entries(day="2026-07-13")[0]
        self.assertEqual(row["posted"], 0)
        self.assertIsNone(row["posted_at"])
        # campo desconhecido é erro de programação; id inexistente é False
        with self.assertRaises(ValueError):
            tsdb.update_entry(eid, foo=1)
        self.assertFalse(tsdb.update_entry(99999, description="x"))

    def test_delete_so_para_manual(self):
        manual = self._entry()
        self.assertTrue(tsdb.delete_entry(manual))
        self.assertFalse(tsdb.delete_entry(manual))  # já foi
        self._suggestion()
        srow = tsdb.list_entries(status="suggested")[0]
        with self.assertRaises(ValueError):
            tsdb.delete_entry(srow["id"])  # de reunião: descarta, não apaga

    # -- clientes / aliases / resolve -----------------------------------------
    def test_resolve_client_nome_e_alias_nocase(self):
        cid = tsdb.add_client("Aurora")
        tsdb.add_alias(cid, "aurorra farma")
        self.assertEqual(tsdb.resolve_client("aurora"), (cid, "Aurora"))
        self.assertEqual(tsdb.resolve_client("AURORA"), (cid, "Aurora"))
        self.assertEqual(tsdb.resolve_client("  Aurorra   Farma "), (cid, "Aurora"))
        self.assertEqual(tsdb.resolve_client("Desconhecida  SA"), (None, "Desconhecida SA"))
        self.assertEqual(tsdb.resolve_client("   "), (None, ""))

    def test_add_client_idempotente_e_alias_conflito(self):
        cid = tsdb.add_client("Orbita")
        self.assertEqual(tsdb.add_client("  ORBITA "), cid)  # NOCASE + normalização
        aid = tsdb.add_alias(cid, "orbita studio")
        self.assertEqual(tsdb.add_alias(cid, "Orbita Studio"), aid)  # mesmo dono: no-op
        outro = tsdb.add_client("Delta Peças")
        with self.assertRaises(sqlite3.IntegrityError):
            tsdb.add_alias(outro, "orbita studio")  # alias de outro cliente
        with self.assertRaises(ValueError):
            tsdb.add_client("   ")

    def test_merge_client(self):
        errado = tsdb.add_client("Aurorra")
        certo = tsdb.add_client("Aurora")
        tsdb.add_alias(errado, "aurorra sa")
        pid = tsdb.add_project(errado, "123456")
        eid = self._entry(client_id=errado)
        tsdb.merge_client(errado, certo)
        row = tsdb.list_entries(day="2026-07-13")[0]
        self.assertEqual(row["client_id"], certo)
        self.assertEqual(row["client_name"], "Aurora")
        # nome antigo virou alias do destino; alias e projeto re-apontados
        self.assertEqual(tsdb.resolve_client("aurorra"), (certo, "Aurora"))
        self.assertEqual(tsdb.resolve_client("aurorra sa"), (certo, "Aurora"))
        self.assertEqual(tsdb.list_projects(certo)[0]["id"], pid)
        self.assertEqual([c["name"] for c in tsdb.list_clients()], ["Aurora"])
        self.assertIsNotNone(eid)

    def test_client_history_recencia_e_dedupe(self):
        """Pré-preenchimento da UI: projetos/descrições por cliente vêm do
        HISTÓRICO (recência), com dedupe NOCASE; cadastrado sem uso entra."""
        self._entry(client_text="Vetra", project_text="123456",
                    description="analise notas")
        self._entry(start_time="14:00", end_time="15:00", client_text="vetra",
                    project_text="GAP 1", description="Analise Notas")
        self._entry(work_date="2026-07-14", client_text="Delta Peças",
                    project_text="MM03", status="discarded")
        kid = tsdb.add_client("Kidora")
        tsdb.add_project(kid, "654321")
        hist = tsdb.client_history()
        keys = list(hist)
        self.assertEqual(keys[0].casefold(), "vetra")           # último usado 1º
        self.assertEqual(hist[keys[0]]["projects"], ["GAP 1", "123456"])  # recência
        self.assertEqual(len(hist[keys[0]]["descriptions"]), 1)    # dedupe NOCASE
        self.assertNotIn("Delta Peças", keys)                            # descartado fora
        self.assertEqual(hist["Kidora"]["projects"], ["654321"])      # cadastrado s/ uso

    def test_known_client_names_uniao_cadastro_e_crus(self):
        tsdb.add_client("Vetra")
        inativo = tsdb.add_client("Antiga")
        tsdb.set_client_active(inativo, False)
        self._entry(client_text="Delta Peças")                       # cru em uso
        self._entry(start_time="14:00", end_time="15:00",
                    client_text="Doceva", status="discarded")  # descartado: fora
        names = tsdb.known_client_names()
        self.assertIn("Vetra", names)
        self.assertIn("Delta Peças", names)
        self.assertNotIn("Doceva", names)
        self.assertNotIn("Antiga", names)   # inativo sai dos combos

    def test_rename_e_desativa_cliente(self):
        cid = tsdb.add_client("Aurorra")
        tsdb.rename_client(cid, "Aurora")
        self.assertEqual(tsdb.resolve_client("aurora"), (cid, "Aurora"))
        with self.assertRaises(ValueError):
            tsdb.rename_client(cid, "  ")
        with self.assertRaises(ValueError):
            tsdb.rename_client(99999, "X")
        tsdb.set_client_active(cid, False)
        self.assertEqual(tsdb.resolve_client("aurora"), (None, "aurora"))  # sai do resolve
        self.assertEqual(tsdb.list_clients(), [])
        self.assertEqual(len(tsdb.list_clients(active_only=False)), 1)
        tsdb.set_client_active(cid, True)  # reativar volta ao normal
        self.assertEqual(tsdb.resolve_client("aurora"), (cid, "Aurora"))

    def test_projects_por_cliente(self):
        a = tsdb.add_client("Vetra")
        b = tsdb.add_client("Delta Peças")
        p1 = tsdb.add_project(a, "123456", "Reforma tributária")
        self.assertEqual(tsdb.add_project(a, " 123456 "), p1)  # idempotente
        tsdb.add_project(b, "123456")  # mesmo código, outro cliente: ok
        tsdb.add_project(a, "GAP ID 3.4.07-G14")
        self.assertEqual(len(tsdb.list_projects(a)), 2)
        self.assertEqual(len(tsdb.list_projects(b)), 1)

    # -- sugestões: dedupe + regra do reprocesso -------------------------------
    def test_upsert_suggestion_ciclo_completo(self):
        self.assertEqual(self._suggestion(), "created")
        # reprocesso enquanto 'suggested': atualiza (IA corrigiu o cliente)
        self.assertEqual(self._suggestion(client_text="Usina Vetra"), "updated")
        row = tsdb.list_entries(status="suggested")[0]
        self.assertEqual(row["client_text"], "Usina Vetra")
        # confirmada: dado do usuário vence a IA — reprocesso não toca
        tsdb.update_entry(row["id"], status="confirmed")
        self.assertEqual(self._suggestion(client_text="Outra"), "skipped")
        self.assertEqual(tsdb.list_entries(day="2026-07-13")[0]["client_text"],
                         "Usina Vetra")
        # descartada idem (tombstone impede ressurreição)
        outra = "2026-07-13T16:00:00"
        self._suggestion(key=outra)
        sid = tsdb.list_entries(status="suggested")[0]["id"]
        tsdb.update_entry(sid, status="discarded")
        self.assertEqual(self._suggestion(key=outra), "skipped")
        with self.assertRaises(ValueError):
            tsdb.upsert_suggestion({"work_date": "2026-07-13", "start_time": "10:00",
                                    "end_time": "11:00"})  # sem chave de dedupe

    def test_dedupe_no_nivel_do_banco(self):
        key = "2026-07-13T09:00:00"
        self._entry(meeting_started_at=key, origin="scriba")
        with self.assertRaises(sqlite3.IntegrityError):
            self._entry(start_time="14:00", end_time="15:00",
                        meeting_started_at=key, origin="scriba")

    # -- sugestões de fonte externa (v3: mod de horas do Claude Code) -----------
    def _source(self, key="claude:simpar:2026-07-13:0800", **kw):
        rec = {"source_key": key, "work_date": "2026-07-13", "start_time": "08:00",
               "end_time": "10:00", "client_text": "SIMPAR", "project_text": "",
               "description": "inicio desenvolvimento FM"}
        rec.update(kw)
        return tsdb.upsert_source_suggestion(rec, origin="claude")

    def test_migracao_v2_para_v3_preserva(self):
        """Banco v2 (DDL v1 + migração v2) ganha source_key sem perder linha."""
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            c.row_factory = sqlite3.Row
            for ddl in tsdb._DDL_V1:
                c.execute(ddl)
            tsdb._migrate_v2(c)
            c.execute("PRAGMA user_version = 2")
            c.execute("""INSERT INTO entries (work_date, start_time, end_time,
                             minutes, client_text, created_at, updated_at)
                         VALUES ('2026-07-01', '08:00', '09:00', 60, 'Vetra', 'x', 'x')""")
        rows = tsdb.list_entries(day="2026-07-01")  # connect() migra v2 -> atual
        self.assertEqual(len(rows), 1)
        self.assertIsNone(rows[0]["source_key"])
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            self.assertEqual(c.execute("PRAGMA user_version").fetchone()[0],
                             tsdb.SCHEMA_VERSION)

    def test_migracao_v3_para_v4_preserva(self):
        """Banco v3 ganha comp_time (horas a compensar) zerado sem perder linha
        nem a marca de hora extra."""
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            c.row_factory = sqlite3.Row
            for ddl in tsdb._DDL_V1:
                c.execute(ddl)
            tsdb._migrate_v2(c)
            for ddl in tsdb._DDL_V3:
                c.execute(ddl)
            c.execute("PRAGMA user_version = 3")
            c.execute("""INSERT INTO entries (work_date, start_time, end_time,
                             minutes, client_text, overtime, created_at, updated_at)
                         VALUES ('2026-07-01', '18:00', '20:00', 120, 'Vetra', 1,
                                 'x', 'x')""")
        rows = tsdb.list_entries(day="2026-07-01")  # connect() migra v3 -> v4
        self.assertEqual(len(rows), 1)
        self.assertEqual((rows[0]["overtime"], rows[0]["comp_time"]), (1, 0))
        with sqlite3.connect(str(tsdb.DB_PATH)) as c:
            self.assertEqual(c.execute("PRAGMA user_version").fetchone()[0], 4)

    def test_horas_a_compensar_exclusiva_com_extra(self):
        """comp_time grava e alterna como o overtime, mas as duas se excluem:
        um apontamento é hora extra OU a compensar."""
        eid = tsdb.add_entry(work_date="2026-07-01", start_time="19:00",
                             end_time="21:00", client_text="Vetra", comp_time=True)
        row = tsdb.list_entries(day="2026-07-01")[0]
        self.assertEqual((row["overtime"], row["comp_time"]), (0, 1))
        with self.assertRaises(ValueError):
            tsdb.add_entry(work_date="2026-07-02", start_time="19:00",
                           end_time="21:00", client_text="Vetra",
                           overtime=True, comp_time=True)
        with self.assertRaises(ValueError):   # liga extra sem desligar compensar
            tsdb.update_entry(eid, overtime=True)
        self.assertTrue(tsdb.update_entry(eid, overtime=True, comp_time=False))
        row = tsdb.list_entries(day="2026-07-01")[0]
        self.assertEqual((row["overtime"], row["comp_time"]), (1, 0))
        self.assertEqual(tsdb.list_entries(day="2026-07-02"), [])

    def test_upsert_source_ciclo_completo(self):
        result, sid = self._source()
        self.assertEqual(result, "created")
        row = tsdb.list_entries(status="suggested")[0]
        self.assertEqual((row["id"], row["origin"], row["minutes"]), (sid, "claude", 120))
        # bloco cresceu e ganhou OS enquanto 'suggested': atualiza tudo
        self.assertEqual(self._source(end_time="11:30", project_text="100041",
                                      description="FM: tabelas e classes"),
                         ("updated", sid))
        row = tsdb.list_entries(status="suggested")[0]
        self.assertEqual((row["end_time"], row["minutes"], row["project_text"],
                          row["description"]),
                         ("11:30", 210, "100041", "FM: tabelas e classes"))
        # confirmada: o usuário vence o reenvio
        tsdb.update_entry(sid, status="confirmed")
        self.assertEqual(self._source(end_time="12:00"), ("skipped", sid))
        self.assertEqual(tsdb.list_entries(day="2026-07-13")[0]["end_time"], "11:30")
        # descartada: tombstone, não volta e não se apaga
        _, other = self._source(key="claude:simpar:2026-07-13:1400",
                                start_time="14:00", end_time="15:00")
        tsdb.update_entry(other, status="discarded")
        self.assertEqual(self._source(key="claude:simpar:2026-07-13:1400",
                                      start_time="14:00", end_time="16:00"),
                         ("skipped", other))
        with self.assertRaises(ValueError):
            tsdb.delete_entry(other)
        with self.assertRaises(ValueError):
            self._source(key="")
        with self.assertRaises(ValueError):
            tsdb.upsert_source_suggestion({"source_key": "k", "work_date": "2026-07-13",
                                           "start_time": "08:00", "end_time": "09:00"},
                                          origin="")

    def test_source_key_nao_colide_com_reuniao(self):
        """Chaves de reunião e de fonte externa vivem em colunas separadas."""
        self._suggestion(key="2026-07-13T09:00:00")
        self.assertEqual(self._source(key="2026-07-13T09:00:00")[0], "created")
        self.assertEqual(len(tsdb.list_entries(status="suggested")), 2)

    def test_known_client_spelling(self):
        tsdb.add_entry(work_date="2026-07-01", start_time="08:00", end_time="09:00",
                       client_text="SIMPAR")
        tsdb.add_client("Coruripe")
        self.assertEqual(tsdb.known_client_spelling("Simpar"), "SIMPAR")
        self.assertEqual(tsdb.known_client_spelling("coruripe"), "Coruripe")
        self.assertEqual(tsdb.known_client_spelling("  Nova   SA "), "Nova SA")

    # -- totais ----------------------------------------------------------------
    def test_totais_excluem_suggested_e_discarded(self):
        self._entry()                                            # 300 confirmados
        e2 = self._entry(start_time="14:00", end_time="17:00")   # 180 confirmados
        tsdb.set_posted([e2], True)
        self._suggestion(key="2026-07-13T18:00:00")              # 60 sugeridos
        d = self._entry(work_date="2026-07-14", start_time="08:00", end_time="09:00",
                        status="discarded")
        summary = tsdb.month_summary("2026-07")
        self.assertEqual(summary["total"], 480)
        self.assertEqual(summary["posted"], 180)
        self.assertEqual(summary["unposted"], 300)
        self.assertEqual(summary["suggested"], 60)
        self.assertEqual(tsdb.day_totals("2026-07"), {"2026-07-13": 480})
        self.assertIsNotNone(d)

    def test_set_posted_lote(self):
        ids = [self._entry(), self._entry(start_time="14:00", end_time="17:00")]
        self.assertEqual(tsdb.set_posted(ids, True), 2)
        self.assertEqual(tsdb.set_posted([], True), 0)
        rows = tsdb.list_entries(day="2026-07-13", posted=True)
        self.assertEqual(len(rows), 2)
        self.assertEqual(tsdb.set_posted(ids, False), 2)
        self.assertEqual(tsdb.list_entries(day="2026-07-13", posted=True), [])

    # -- dias especiais ---------------------------------------------------------
    def test_day_notes(self):
        tsdb.set_day_note("2026-07-09", "feriado")
        tsdb.set_day_note("2026-07-09", "FERIADO estadual")  # upsert
        tsdb.set_day_note("2026-07-10", "férias")
        tsdb.set_day_note("2026-07-10", "")                  # vazio remove
        self.assertEqual(tsdb.day_notes_month("2026-07"),
                         {"2026-07-09": "FERIADO estadual"})
        with self.assertRaises(ValueError):
            tsdb.set_day_note("hoje", "feriado")

    # -- backup ------------------------------------------------------------------
    def test_backup_daily_uma_vez_por_dia(self):
        from scriba import config

        state0 = util.STATE_PATH
        util.STATE_PATH = self.tmp / "state.json"
        try:
            ts = config.Timesheet(enabled=True, backup_dir=str(self.tmp / "bk"))
            # dormência: sem banco, não roda nem marca o dia (tenta de novo depois)
            self.assertIsNone(tsdb.backup_daily(ts))
            self.assertNotIn("timesheet_last_backup", util.read_state())
            self._entry()
            out = tsdb.backup_daily(ts)
            self.assertIsNotNone(out)
            self.assertTrue(out.exists())
            self.assertIn("timesheet_last_backup", util.read_state())
            # mesmo dia: em dia, não roda de novo
            self.assertIsNone(tsdb.backup_daily(ts))
            # "ontem" no state: volta a rodar
            util.update_state(timesheet_last_backup="2020-01-01")
            self.assertIsNotNone(tsdb.backup_daily(ts))
        finally:
            util.STATE_PATH = state0

    def test_backup_gera_valido_e_rotaciona(self):
        self._entry()
        dest = self.tmp / "bk"
        out = tsdb.backup(dest, keep=3)
        self.assertIsNotNone(out)
        self.assertTrue(out.exists())
        with sqlite3.connect(str(out)) as c:
            self.assertEqual(c.execute("PRAGMA integrity_check").fetchone()[0], "ok")
            self.assertEqual(c.execute("SELECT COUNT(*) FROM entries").fetchone()[0], 1)
        # rotação: 3 antigos + o de hoje = 4 -> mantém os 3 mais novos
        for d in ("2020-01-01", "2020-01-02", "2020-01-03"):
            (dest / f"timesheet-{d}.db").write_bytes(b"velho")
        tsdb.backup(dest, keep=3)
        left = sorted(p.name for p in dest.glob("timesheet-*.db"))
        self.assertEqual(len(left), 3)
        self.assertNotIn("timesheet-2020-01-01.db", left)
        self.assertIn(out.name, left)


    # -- cadastro de OS por cliente --------------------------------------------
    def test_normaliza_codigo_de_os(self):
        n = tsdb.normalize_project_code
        self.assertEqual(n("OC 20933"), "20933")
        self.assertEqual(n("os: 20933"), "20933")
        self.assertEqual(n("GAP-401220"), "401220")
        self.assertEqual(n(" 20933 "), "20933")
        # texto livre fica como veio (só espaços normalizados)
        self.assertEqual(n("Relatório  de Cubagem"), "Relatório de Cubagem")
        self.assertEqual(n("GAP ID 3.4.07-G14"), "GAP ID 3.4.07-G14")
        # "OC 20933" e "20933" são a MESMA OS do cliente
        cid = tsdb.add_client("Delta")
        pid = tsdb.add_project(cid, "OC 20933")
        self.assertEqual(tsdb.add_project(cid, "20933"), pid)
        self.assertEqual(tsdb.list_projects(cid)[0]["code"], "20933")
        self.assertEqual(tsdb.find_project(cid, "oc 20933"), pid)

    def test_seed_registry_do_historico(self):
        """Clientes em texto cru viram cadastro (grafia mais usada), cada OS
        vira OS DAQUELE cliente e os apontamentos são ligados; descartados não
        geram cliente; dry_run não grava nada."""
        self._entry(client_text="Simpar", project_text="100041")
        self._entry(client_text="SIMPAR", project_text="100041", start_time="14:00",
                    end_time="15:00")
        self._entry(client_text="Simpar", project_text="21312", start_time="15:00",
                    end_time="16:00")
        self._entry(client_text="Delta", project_text="OC 20933", start_time="16:00",
                    end_time="17:00")
        self._entry(client_text="Delta", project_text="20933", start_time="17:00",
                    end_time="18:00")
        dead = self._entry(client_text="pessoal", start_time="18:00", end_time="19:00")
        tsdb.update_entry(dead, status="discarded")

        preview = tsdb.seed_registry(dry_run=True)
        self.assertEqual(preview["clients"], ["Delta", "Simpar"])
        self.assertEqual(preview["projects"],
                         [("Delta", "20933"), ("Simpar", "100041"), ("Simpar", "21312")])
        self.assertEqual(preview["entries"], 5)
        self.assertEqual(tsdb.list_clients(), [])          # dry_run desfez
        self.assertTrue(all(e["client_id"] is None for e in tsdb.list_entries()))

        self.assertEqual(tsdb.seed_registry(), preview)
        rows = [e for e in tsdb.list_entries() if e["status"] != "discarded"]
        self.assertTrue(all(e["client_id"] and e["project_id"] for e in rows))
        self.assertTrue(all(e["client_text"] == "" and e["project_text"] == "" for e in rows))
        self.assertEqual({e["project_code"] for e in rows if e["client_name"] == "Delta"},
                         {"20933"})
        # idempotente: rodar de novo não acha nada
        self.assertEqual(tsdb.seed_registry(),
                         {"clients": [], "projects": [], "entries": 0})

    def test_link_entries_depois_do_alias(self):
        cid = tsdb.add_client("Coruripe")
        eid = self._entry(client_text="Usina Cururipe", project_text="403240")
        self.assertEqual(tsdb.link_entries(), 0)            # grafia não resolve ainda
        tsdb.add_alias(cid, "Usina Cururipe")
        self.assertEqual(tsdb.link_entries([eid]), 1)
        e = tsdb.list_entries()[0]
        self.assertEqual((e["client_name"], e["project_code"]), ("Coruripe", "403240"))

    def test_merge_client_preserva_os_dos_apontamentos(self):
        """Mesma OS nos dois clientes: os apontamentos da origem passam para a
        OS do destino - antes o cascade apagava a OS e o SET NULL deixava os
        apontamentos SEM OS (justamente o caso Cururipe → Coruripe)."""
        dst = tsdb.add_client("Coruripe")
        src = tsdb.add_client("Cururipe")
        p_dst = tsdb.add_project(dst, "403240")
        p_src = tsdb.add_project(src, "403240")
        only_src = tsdb.add_project(src, "999")
        self._entry(client_id=src, project_id=p_src)
        self._entry(client_id=src, project_id=only_src, start_time="14:00", end_time="15:00")
        tsdb.merge_client(src, dst)
        rows = tsdb.list_entries()
        self.assertEqual([r["client_id"] for r in rows], [dst, dst])
        self.assertEqual([r["project_id"] for r in rows], [p_dst, only_src])
        self.assertEqual(sorted(p["code"] for p in tsdb.list_projects(dst)), ["403240", "999"])
        self.assertEqual(tsdb.resolve_client("cururipe"), (dst, "Coruripe"))

    def test_desativar_os(self):
        cid = tsdb.add_client("Simpar")
        pid = tsdb.add_project(cid, "20990")
        tsdb.set_project_active(pid, False)
        self.assertEqual(tsdb.list_projects(cid), [])
        self.assertEqual(len(tsdb.list_projects(cid, active_only=False)), 1)


if __name__ == "__main__":
    unittest.main()
