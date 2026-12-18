"""`scribadev live`: a transcrição ao vivo de uma call em andamento, para agentes.

Tudo em tempdir; a config e o vocabulário são trocados por dublês (nunca lê o
config.toml nem o vocabulário reais).

Roda sem dependências externas:  python -m unittest discover -s tests
"""

import io
import json
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from datetime import datetime, timedelta
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scriba import cli  # noqa: E402


def _linha(start, text):
    return json.dumps({"start": start, "end": start + 4, "text": text}) + "\n"


class CliLiveTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="scriba_clilive_"))
        self.rec = self.tmp / "gravacoes"
        self.rec.mkdir()
        self.cfg = SimpleNamespace(
            whisper=SimpleNamespace(engine="apple", live=True, hotwords=""),
            output=SimpleNamespace(resolved_recordings_dir=lambda: self.rec),
        )
        patches = [
            mock.patch("scriba.config.load", lambda: self.cfg),
            mock.patch("scriba.live_tail.corretor_do_vocabulario", lambda _h: None),
        ]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _gravacao(self, nome, *, status="recording", started_at=None, mic="", loop="",
                  title=""):
        folder = self.rec / "2026" / "12" / "18" / nome
        folder.mkdir(parents=True)
        started_at = started_at or (datetime.now() - timedelta(minutes=20)).isoformat(timespec="seconds")
        meta = {"status": status, "started_at": started_at, "title": title}
        (folder / "meta.json").write_text(json.dumps(meta), encoding="utf-8")
        if mic is not None:
            (folder / "mic.live.jsonl").write_text(mic, encoding="utf-8")
        if loop is not None:
            (folder / "loopback.live.jsonl").write_text(loop, encoding="utf-8")
        return folder

    def _run(self, *argv):
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = cli.main(["live", *argv])
        return rc, buf.getvalue()

    def test_acha_a_call_em_andamento_e_intercala_voce_e_outros(self):
        self._gravacao("09-00_Daily", status="done", mic=_linha(1, "call antiga"))
        self._gravacao("10-00", started_at="2026-12-18T10:00:00",
                       mic=_linha(30, "eu acho que é a BAdI") + _linha(5, "bom dia"),
                       loop=_linha(12, "vamos ver a fórmula") + '{"start": 40, "te')
        rc, out = self._run()
        self.assertEqual(rc, 0)
        falas = [ln for ln in out.splitlines() if ln.startswith("[")]
        self.assertEqual(falas, [
            "[10:00:05] Você: bom dia",
            "[10:00:12] Outros: vamos ver a fórmula",
            "[10:00:30] Você: eu acho que é a BAdI",
        ])   # a linha pela metade (helper escrevendo) fica de fora
        self.assertNotIn("call antiga", out)

    def test_json_traz_a_estrutura_para_agentes(self):
        folder = self._gravacao("10-00", started_at="2026-12-18T10:00:00", title="Lupo SD",
                                mic=_linha(5, "bom dia"), loop="")
        rc, out = self._run("--json")
        self.assertEqual(rc, 0)
        data = json.loads(out)
        self.assertEqual(data["folder"], str(folder))
        self.assertTrue(data["recording"])
        self.assertEqual(data["title"], "Lupo SD")
        self.assertIsNone(data["window_s"])
        self.assertEqual(data["lines"], [
            {"at": "10:00:05", "offset_s": 5.0, "who": "Você", "text": "bom dia"}])

    def test_desde_corta_pelo_tempo_decorrido_da_call(self):
        inicio = (datetime.now() - timedelta(minutes=20)).isoformat(timespec="seconds")
        self._gravacao("10-00", started_at=inicio,
                       mic=_linha(60, "do começo") + _linha(19 * 60, "do fim"))
        rc, out = self._run("--desde", "5m", "--json")
        self.assertEqual(rc, 0)
        data = json.loads(out)
        self.assertEqual([f["text"] for f in data["lines"]], ["do fim"])
        self.assertEqual(data["window_s"], 300)

    def test_sem_call_em_andamento(self):
        self._gravacao("09-00", status="done", mic=_linha(1, "x"))
        rc, out = self._run()
        self.assertEqual(rc, 1)
        self.assertIn("nenhuma call sendo gravada", out)

    def test_gravacao_sem_ao_vivo_explica_o_motivo(self):
        self.cfg.whisper.engine = "local"
        self._gravacao("10-00", mic=None, loop=None)
        rc, out = self._run()
        self.assertEqual(rc, 3)
        self.assertIn("Transcrever ao vivo", out)

    def test_ao_vivo_ligado_mas_helper_ainda_nao_escreveu(self):
        self._gravacao("10-00", mic=None, loop=None)
        rc, out = self._run()
        self.assertEqual(rc, 3)
        self.assertIn("ainda não começou", out)

    def test_call_sem_fala_ainda(self):
        self._gravacao("10-00", mic="", loop="")
        rc, out = self._run()
        self.assertEqual(rc, 0)
        self.assertIn("ninguém falou nada ainda", out)

    def test_pasta_explicita_le_gravacao_ja_encerrada(self):
        folder = self._gravacao("09-00", status="done", started_at="2026-12-18T09:00:00",
                                mic=_linha(10, "fechado"))
        rc, out = self._run("--pasta", str(folder))
        self.assertEqual(rc, 0)
        self.assertIn("[09:00:10] Você: fechado", out)

    def test_entradas_invalidas(self):
        rc, out = self._run("--pasta", str(self.tmp / "nao-existe"))
        self.assertEqual(rc, 2)
        rc, out = self._run("--desde", "abc")
        self.assertEqual(rc, 2)
        self.assertIn("--desde", out)

    def test_vocabulario_corrige_o_texto(self):
        self._gravacao("10-00", started_at="2026-12-18T10:00:00", mic=_linha(5, "a badi do mm"))
        fake = lambda _h: (lambda t: [("a BAdI", "a badi"), ("do mm", None)])  # noqa: E731
        with mock.patch("scriba.live_tail.corretor_do_vocabulario", fake):
            rc, out = self._run()
        self.assertEqual(rc, 0)
        self.assertIn("Você: a BAdI do mm", out)

    def test_duracao(self):
        self.assertEqual(cli._duracao_s("10m"), 600)
        self.assertEqual(cli._duracao_s("90s"), 90)
        self.assertEqual(cli._duracao_s("1h"), 3600)
        self.assertEqual(cli._duracao_s("15"), 900)
        self.assertEqual(cli._duracao_s("1,5m"), 90)
        for ruim in ("", "0m", "-3m", "xm"):
            with self.assertRaises(ValueError):
                cli._duracao_s(ruim)


if __name__ == "__main__":
    unittest.main()
