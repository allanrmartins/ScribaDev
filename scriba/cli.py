"""CLI do ScribaDev."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

from . import __version__, plat


class _VersionAction(argparse.Action):
    """`--version` mostra a versão COM o build do git (sobe a cada commit/push)."""

    def __call__(self, parser, namespace, values, option_string=None):
        from . import updates

        print(f"scribadev {updates.build_string()}")
        parser.exit()


class _StampWriter:
    """Prefixa cada LINHA com HH:MM:SS — dá timestamp ao process.log do subprocesso de
    `process` (antes os prints de transcrição/diarização/resumo saíam sem hora).

    Também FORÇA O FLUSH a cada quebra de linha (#179): o process.log é um arquivo,
    e stdout ligado a arquivo é block-buffered em 8 KB. Sem isto, o progresso do
    filho só chegava ao disco quando ele MORRIA: filho pendurado deixava o
    process.log vazio, que é exatamente onde a causa do travamento estaria escrita.
    Era um log que só registrava quem crashava. O tamanho do process.log também é
    um dos sinais de vida do watchdog do pai (main._sinais_do_filho), e só se movia
    de 8 KB em 8 KB.
    """

    def __init__(self, stream):
        self._s = stream
        self._bol = True  # begin-of-line: a próxima escrita inicia uma linha

    def write(self, text) -> int:
        import time

        s, bol = self._s, self._bol
        quebrou = False
        for i, part in enumerate(str(text).split("\n")):
            if i > 0:
                s.write("\n")
                bol = True
                quebrou = True
            if part and bol:
                s.write(time.strftime("%H:%M:%S "))
                bol = False
            if part:
                s.write(part)
        self._bol = bol
        if quebrou:
            self.flush()
        return len(text)

    def flush(self) -> None:
        try:
            self._s.flush()
        except Exception:
            pass

    def __getattr__(self, name):
        return getattr(self._s, name)


def _timestamp_subprocess_output() -> None:
    """Liga o HH:MM:SS por linha na saída do subprocesso `process` (vai pro process.log)."""
    if sys.stdout is not None and not isinstance(sys.stdout, _StampWriter):
        sys.stdout = _StampWriter(sys.stdout)
    if sys.stderr is not None and not isinstance(sys.stderr, _StampWriter):
        sys.stderr = _StampWriter(sys.stderr)


def main(argv: list[str] | None = None) -> int:
    # stdout/stderr SEMPRE em UTF-8, sem morrer por caractere (#187): no exe
    # congelado o filho de processamento herda o handle do process.log e o
    # Python o embrulha na codepage ANSI (cp1252) - o primeiro print com um
    # caractere fora dela (a seta do transcode) derrubava o processo INTEIRO
    # com rc=1 DEPOIS da nota pronta: toast de falha em toda reunião e meta
    # sem os .opus. Quem lê o process.log já lê como utf-8/replace.
    for _s in (sys.stdout, sys.stderr):
        try:
            if _s is not None and hasattr(_s, "reconfigure"):
                _s.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass  # stream exótico: seguir com o que há é melhor que não subir

    # ANTES de qualquer shutil.which: app lançado do Finder/Dock/LaunchAgent recebe
    # do launchd um PATH mínimo (/usr/bin:/bin:/usr/sbin:/sbin) e não enxerga o
    # `claude` (~/.local/bin) nem o `ffmpeg` (/opt/homebrew/bin) — a UI dizia que
    # não estavam instalados só na instalação pelo DMG. No-op no Windows.
    plat.ensure_user_path()

    parser = argparse.ArgumentParser(
        prog="scribadev",
        description="Gravação e transcrição automática de reuniões do Microsoft Teams — local e privada.",
    )
    parser.add_argument("--version", action=_VersionAction, nargs=0,
                        help="mostra a versão (semver + build do git)")
    sub = parser.add_subparsers(dest="cmd")

    p_run = sub.add_parser("run", help="inicia o app de bandeja (monitora calls do Teams)")
    p_run.add_argument("--minimized", action="store_true",
                       help="inicia só na bandeja, sem abrir a janela (usado pelo autostart)")

    p_rec = sub.add_parser("record", help="grava manualmente por N segundos (teste)")
    p_rec.add_argument("seconds", type=int)
    p_rec.add_argument("--no-ui", action="store_true", help="sem a pílula flutuante")

    p_tr = sub.add_parser("transcribe", help="(re)transcreve uma pasta de reunião")
    p_tr.add_argument("folder", type=Path)
    p_tr.add_argument("--cpu", action="store_true", help="força transcrição em CPU")
    p_tr.add_argument("--speakers", type=int, default=None, metavar="N",
                      help="nº de participantes remotos: trava a diarização em N vozes (persiste no meta)")

    p_su = sub.add_parser("summarize", help="(re)gera o resumo e o notas.md de uma pasta de reunião")
    p_su.add_argument("folder", type=Path)

    p_proc = sub.add_parser("process", help="transcreve + resume + exporta uma pasta de reunião")
    p_proc.add_argument("folder", type=Path)
    p_proc.add_argument(
        "--when-ready", action="store_true",
        help="espera a gravação terminar e SÓ ENTÃO carrega o modelo (não segura a GPU "
             "durante a call); usado pelo app",
    )
    p_proc.add_argument("--speakers", type=int, default=None, metavar="N",
                        help="nº de participantes remotos: trava a diarização em N vozes (persiste no meta)")
    p_proc.add_argument("--cpu", action="store_true",
                        help="força transcrição E diarização em CPU (#115: recuperação pós-erro de GPU)")

    p_split = sub.add_parser(
        "split", help="corta uma reunião já processada em duas no offset dado (#37)"
    )
    p_split.add_argument("folder", type=Path)
    p_split.add_argument(
        "offset", help="ponto do corte relativo ao início: HH:MM:SS, MM:SS ou SS"
    )

    sub.add_parser("devices", help="lista dispositivos de áudio (microfone e loopback)")

    # infraestrutura, não comando de usuário (SUPPRESS): a sonda de áudio roda em
    # processo isolado (util._audio_probe) e no app CONGELADO não existe
    # `python -m scriba.audioprobe` — o subprocesso é o próprio exe com subcomando.
    p_probe = sub.add_parser("audioprobe", help=argparse.SUPPRESS)
    p_probe.add_argument("mode", nargs="?", default="", choices=("", "list"))
    sub.add_parser("detect", help="modo debug: imprime as transições de estado da detecção")
    sub.add_parser("wizard", help="assistente de perfil: gera o prompt.md e as hotwords")

    p_doc = sub.add_parser("doctor", help="diagnóstico do ambiente")
    p_doc.add_argument("--toast", action="store_true", help="dispara uma notificação de teste")

    p_comp = sub.add_parser(
        "components",
        help="baixa/instala os componentes pesados sem abrir a GUI — mesmo fluxo do "
             "wizard/Configurações → Sobre (retry de campo, #164)")
    p_comp.add_argument("--model", metavar="NOME", default=None,
                        help="modelo Whisper a baixar (ex.: small, medium, large-v3)")
    p_comp.add_argument("--cuda", action="store_true",
                        help="bibliotecas NVIDIA (cuBLAS/cuDNN, ~3 GB)")
    p_comp.add_argument("--voices", action="store_true",
                        help="separação de vozes (torch + pyannote, ~3 GB)")
    p_comp.add_argument("--check", action="store_true",
                        help="só verifica se os componentes de voz já baixados importam neste "
                             "app (sem baixar nada); sai com 1 se não (#196/#197)")

    p_auto = sub.add_parser("autostart", help="liga/desliga o início automático com o Windows")
    p_auto.add_argument("mode", choices=["on", "off"])

    p_sc = sub.add_parser("shortcut", help="cria atalhos do ScribaDev (Área de Trabalho e menu Iniciar)")
    p_sc.add_argument("--desktop-only", action="store_true", help="só na Área de Trabalho")
    p_sc.add_argument("--start-menu-only", action="store_true", help="só no menu Iniciar")

    p_purge = sub.add_parser("purge", help="apaga gravações já transcritas além do prazo de retenção")
    p_purge.add_argument("--days", type=int, default=None, help="sobrepõe [audio].retention_days do config")
    p_purge.add_argument("--dry-run", action="store_true", help="só lista o que seria apagado")

    sub.add_parser("reindex", help="reconstrói o índice de busca das reuniões a partir das pastas (#10)")

    p_search = sub.add_parser("search", help="busca nas reuniões indexadas (texto, participante, cliente, datas)")
    p_search.add_argument("query", nargs="*", help="termos de busca full-text (título/resumo/participantes)")
    p_search.add_argument("--participant", "-p", metavar="NOME", help="filtra por participante (casa parcial)")
    p_search.add_argument("--client", "-c", metavar="CLIENTE", help="filtra por cliente (casa parcial)")
    p_search.add_argument("--since", metavar="AAAA-MM-DD", help="reuniões a partir desta data")
    p_search.add_argument("--until", metavar="AAAA-MM-DD", help="reuniões até esta data")
    p_search.add_argument("--status", default="done", help="status (default: done; use '' p/ todos)")
    p_search.add_argument("--limit", type=int, default=20, help="máximo de resultados (default: 20)")
    p_search.add_argument("--json", action="store_true",
                          help="saída JSON p/ agentes/skills (inclui id p/ o `show` e o snippet do trecho que casou)")

    p_show = sub.add_parser("show", help="mostra a nota de uma reunião (resumo; --transcript p/ a transcrição completa)")
    p_show.add_argument("target", help="pasta da gravação OU id numérico do índice (o id sai no `search --json`)")
    p_show.add_argument("--transcript", action="store_true",
                        help="imprime a transcrição completa em vez do resumo")
    p_show.add_argument("--json", action="store_true",
                        help="saída JSON (meta + participantes + pendências + resumo; com --transcript inclui a transcrição)")

    p_live = sub.add_parser(
        "live", help="o que está sendo falado na call EM ANDAMENTO (precisa do motor apple + ao vivo)")
    p_live.add_argument("--desde", metavar="DURACAO",
                        help="só os últimos N minutos/segundos/horas da call (ex.: 10m, 90s, 1h)")
    p_live.add_argument("--pasta", metavar="PASTA",
                        help="lê esta pasta de gravação em vez de procurar a que está gravando agora")
    p_live.add_argument("--json", action="store_true", help="saída JSON p/ agentes/skills")

    p_upd = sub.add_parser("update", help="checa atualizações (e aplica via git pull, se for instalação via git)")
    p_upd.add_argument("--check", action="store_true", help="só verifica se há nova versão, sem aplicar")

    p_ts = sub.add_parser(
        "timesheet",
        help="apontamento de horas (#118) — dormente até ativar ([timesheet] enabled = true)",
    )
    ts_sub = p_ts.add_subparsers(dest="ts_cmd")
    p_tl = ts_sub.add_parser("list", help="lista os apontamentos do mês, agrupados por dia")
    p_tl.add_argument("--month", metavar="AAAA-MM", default=None, help="mês (default: o corrente)")
    g_tl = p_tl.add_mutually_exclusive_group()
    g_tl.add_argument("--suggested", action="store_true", help="só sugestões pendentes de revisão")
    g_tl.add_argument("--unposted", action="store_true",
                      help="só confirmados ainda não lançados no sistema de horas")
    p_ta = ts_sub.add_parser("add", help="apontamento manual (atividade sem call)")
    p_ta.add_argument("--date", metavar="AAAA-MM-DD", default=None, help="data (default: hoje)")
    p_ta.add_argument("--start", required=True, metavar="HH:MM", help="hora de início")
    p_ta.add_argument("--end", required=True, metavar="HH:MM", help="hora de fim")
    p_ta.add_argument("--client", required=True, help="cliente (nome ou alias do cadastro)")
    p_ta.add_argument("--project", default="", help="código de OS/GAP (ex.: 123456)")
    p_ta.add_argument("--desc", default="", help="descrição breve da atividade")
    kind = p_ta.add_mutually_exclusive_group()
    kind.add_argument("--extra", action="store_true", help="marca como hora extra")
    kind.add_argument("--compensar", action="store_true",
                      help="marca como horas a compensar (banco de horas)")
    p_ts_s = ts_sub.add_parser(
        "suggest",
        help="cria/atualiza a sugestão de uma fonte externa (ex.: mod de horas do Claude Code)")
    p_ts_s.add_argument("--key", required=True,
                        help="chave estável da unidade de trabalho (dedupe do reenvio)")
    p_ts_s.add_argument("--date", metavar="AAAA-MM-DD", default=None, help="data (default: hoje)")
    p_ts_s.add_argument("--start", required=True, metavar="HH:MM", help="hora de início")
    p_ts_s.add_argument("--end", required=True, metavar="HH:MM", help="hora de fim")
    p_ts_s.add_argument("--client", required=True, help="cliente (nome ou alias do cadastro)")
    p_ts_s.add_argument("--project", default="", help="código de OS/GAP (ex.: 123456)")
    p_ts_s.add_argument("--desc", default="", help="descrição breve da atividade")
    p_ts_s.add_argument("--origin", default="claude", help="origem gravada (default: claude)")
    ts_sub.add_parser("sync", help="varre reuniões prontas e cria as sugestões que faltam")
    ts_sub.add_parser("backup", help="snapshot do timesheet.db (com rotação)")
    p_te = ts_sub.add_parser("export",
                             help="exporta o mês para Excel no layout da planilha de apontamento")
    p_te.add_argument("--month", metavar="AAAA-MM", default=None, help="mês (default: o corrente)")
    p_te.add_argument("--out", metavar="PASTA", default=None,
                      help="pasta de destino (default: [timesheet].export_dir)")
    p_ti = ts_sub.add_parser("import",
                             help="importa o histórico da planilha de apontamento (todas as abas mensais)")
    p_ti.add_argument("xlsx", metavar="PLANILHA.xlsx", help="planilha de apontamento a importar")
    p_ti.add_argument("--dry-run", action="store_true",
                      help="só imprime o relatório do que seria importado, sem gravar nada")

    args = parser.parse_args(argv)

    if not args.cmd:
        parser.print_help()
        return 0
    if args.cmd == "doctor":
        return cmd_doctor(args)
    if args.cmd == "components":
        return cmd_components(args)
    if args.cmd == "detect":
        from .detector import debug_loop

        return debug_loop()
    if args.cmd == "wizard":
        return cmd_wizard()
    if args.cmd == "record":
        from .recorder import record_for

        return record_for(args.seconds, show_ui=not args.no_ui)
    if args.cmd == "devices":
        from .recorder import list_devices

        return list_devices()
    if args.cmd == "audioprobe":
        from . import audioprobe

        return audioprobe.main(args.mode)
    if args.cmd == "transcribe":
        from . import idlewatch
        from .pipeline import transcribe_folder

        try:
            return transcribe_folder(args.folder, force_cpu=args.cpu, num_speakers=args.speakers)
        finally:
            idlewatch.disarm()  # sentinela de travamento (#188): fecha o hang.log
    if args.cmd == "summarize":
        from .pipeline import summarize_folder

        return summarize_folder(args.folder)
    if args.cmd == "split":
        return cmd_split(args)
    if args.cmd == "process":
        from . import addons

        if addons.is_installing():
            # instalação de componentes reescrevendo o addons (#167): importar
            # dali agora = EACCES no meio; melhor recusar com clareza
            print("instalação de componentes em andamento — espere ela terminar "
                  "e rode de novo")
            return 3
        _timestamp_subprocess_output()  # process.log com HH:MM:SS por linha
        from . import notes

        # antes de a nota ser gerada: instalação que já existia quando o padrão
        # embutido virou neutro guarda os textos SAP/ABAP em arquivo, para a ata
        # não mudar sozinha (#181). O `run` faz o mesmo no boot da bandeja; aqui
        # cobre o `scribadev process` rodado na mão e o subprocesso do app.
        notes.freeze_area_defaults()
        from . import idlewatch

        try:
            # o import ENTRA no try: o EACCES do addons costuma estourar já na
            # cadeia de imports pesados (faster_whisper -> huggingface_hub -> ...)
            from .pipeline import process_folder, process_when_ready

            if args.when_ready:
                return process_when_ready(args.folder)
            return 0 if process_folder(args.folder, force_cpu=args.cpu,
                                       num_speakers=args.speakers) else 1
        except OSError as e:
            # componentes danificados (#170): traceback cru de PermissionError
            # não diz nada ao usuário - troca por orientação e rc próprio
            if not addons.is_damaged_error(e):
                raise
            print(f"ERRO: {addons.DAMAGED_HINT}")
            return 4
        finally:
            # sentinela de travamento (#188): fecha o hang.log da pasta (removido
            # se não houve dump); o pipeline arma quando o trabalho pesado começa
            idlewatch.disarm()
    if args.cmd == "run":
        from .main import run_app

        return run_app(minimized=args.minimized)
    if args.cmd == "autostart":
        from .autostart import set_autostart

        return set_autostart(args.mode == "on")
    if args.cmd == "shortcut":
        from .shortcuts import create_shortcuts

        return create_shortcuts(
            desktop=not args.start_menu_only,
            start_menu=not args.desktop_only,
        )
    if args.cmd == "purge":
        import dataclasses

        from .config import load
        from .retention import purge_old_recordings

        cfg = load()
        if args.days is not None:
            cfg = dataclasses.replace(cfg, audio=dataclasses.replace(cfg.audio, retention_days=args.days))
        affected = purge_old_recordings(cfg, dry_run=args.dry_run)
        rec_root = cfg.output.resolved_recordings_dir()
        for folder, age in affected:
            try:
                shown = folder.relative_to(rec_root)
            except ValueError:
                shown = folder.name
            print(f"  {shown} ({age:.0f} dias)")
        verb = "seria(m) apagada(s)" if args.dry_run else "apagada(s)"
        print(f"{len(affected)} gravação(ões) {verb} (retenção: {int(cfg.audio.retention_days)} dias)")
        return 0
    if args.cmd == "reindex":
        from .meetings_index import reindex

        n = reindex()
        print(f"índice reconstruído: {n} reunião(ões) indexada(s)")
        return 0
    if args.cmd == "search":
        return cmd_search(args)
    if args.cmd == "show":
        return cmd_show(args)
    if args.cmd == "live":
        return cmd_live(args)
    if args.cmd == "update":
        return cmd_update(args)
    if args.cmd == "timesheet":
        return cmd_timesheet(args)
    parser.error(f"comando desconhecido: {args.cmd}")
    return 2


def cmd_components(args) -> int:
    """`scribadev components`: baixa os componentes pesados pela linha de comando —
    mesmo worker do wizard/Configurações (#154). Nasceu do #164: o download só
    existia dentro da GUI e não havia como um usuário em campo re-tentar/diagnosticar
    por terminal (no app instalado, o pip roda in-process — scriba.addons)."""
    from . import components

    if getattr(args, "check", False):
        ok, detalhe = components.check_voices()
        print(f"separação de vozes: {'OK' if ok else 'FALHOU'} - {detalhe}")
        return 0 if ok else 1
    plan = components.plan_items(model=args.model, cuda=args.cuda, voices=args.voices)
    if not plan:
        print("nada a fazer - passe --model NOME, --cuda, --voices ou --check (veja --help)")
        return 2
    last_pct = -1

    def _frac(f: int) -> None:  # barra da GUI vira % no console, de 10 em 10
        nonlocal last_pct
        pct = f // 100 * 10
        if pct > last_pct:
            last_pct = pct
            print(f"  {pct}%", flush=True)

    ok, notes = components.run(plan, progress=print, frac=_frac)
    if not ok:
        print(f"falhou: {notes}")
    return 0 if ok else 1


def cmd_split(args) -> int:
    """`scribadev split <pasta> <offset>`: corte retroativo de uma reunião em duas (#37)."""
    from .split import SplitError, parse_offset, split_recording

    try:
        offset = parse_offset(args.offset)
    except ValueError as e:
        print(f"erro: {e}")
        return 2
    try:
        folder1, folder2 = split_recording(args.folder, offset)
    except SplitError as e:
        print(f"erro: {e}")
        return 1
    print(f"dividido em duas reuniões:\n  parte 1: {folder1}\n  parte 2: {folder2}")
    return 0


def _hhmm(minutes: int) -> str:
    """Minutos -> 'H:MM' (formato dos totais da planilha: 5:00, 45:30)."""
    return f"{minutes // 60}:{minutes % 60:02d}"


def cmd_timesheet(args) -> int:
    """`scribadev timesheet`: apontamento de horas (#118).

    Módulo DORMENTE (#126): sem [timesheet].enabled = true nenhum subcomando roda
    nem cria banco — a CLI é ponto de integração e o gate mora aqui.
    """
    from . import timesheet_db as tsdb
    from .config import load

    cfg = load()
    ts = cfg.timesheet
    if not ts.enabled:
        print("apontamento de horas não ativado — ligue com [timesheet] enabled = true "
              "no config.toml (ou pelo botão nas Configurações, quando disponível)")
        return 2
    tsdb.apply_config(ts)
    if args.ts_cmd == "list":
        return _ts_list(args, tsdb)
    if args.ts_cmd == "add":
        return _ts_add(args, tsdb)
    if args.ts_cmd == "suggest":
        return _ts_suggest(args, tsdb)
    if args.ts_cmd == "sync":
        from . import timesheet_suggest

        n = timesheet_suggest.sync_pending(cfg.output.resolved_recordings_dir(), ts)
        print(f"{n} sugestão(ões) nova(s) de apontamento")
        return 0
    if args.ts_cmd == "backup":
        return _ts_backup(ts, tsdb)
    if args.ts_cmd == "export":
        return _ts_export(args, ts)
    if args.ts_cmd == "import":
        return _ts_import(args)
    print("uso: scribadev timesheet {list,add,suggest,sync,backup,export,import} (veja --help)")
    return 2


def _ts_list(args, tsdb) -> int:
    """Lista agrupada por dia: [?] = sugestão a revisar, [L] = já lançado."""
    from datetime import date, datetime

    month = args.month or date.today().strftime("%Y-%m")
    try:
        datetime.strptime(month, "%Y-%m")
    except ValueError:
        print(f"erro: mês inválido (use AAAA-MM): {month!r}")
        return 2
    if args.suggested:
        entries = tsdb.list_entries(month=month, status="suggested")
    elif args.unposted:
        entries = tsdb.list_entries(month=month, status="confirmed", posted=False)
    else:
        entries = [e for e in tsdb.list_entries(month=month) if e["status"] != "discarded"]
    if not entries:
        print(f"nenhum apontamento em {month}.")
        return 0
    totals = tsdb.day_totals(month)
    day = None
    for e in entries:
        if e["work_date"] != day:
            day = e["work_date"]
            total = totals.get(day)
            print(f"{day}" + (f"  ({_hhmm(total)})" if total else ""))
        marks = " [?]" if e["status"] == "suggested" else (" [L]" if e["posted"] else "")
        client = e["client_name"] or e["client_text"] or "-"
        project = e["project_code"] or e["project_text"]
        extra = (" (extra)" if e["overtime"]
                 else " (a compensar)" if e["comp_time"] else "")
        detail = "  ".join(x for x in (client, project, e["description"]) if x)
        print(f"  {e['start_time']}-{e['end_time']}  {_hhmm(e['minutes']):>5}  "
              f"{detail}{extra}{marks}")
    s = tsdb.month_summary(month)
    print(f"{month}: total {_hhmm(s['total'])} | lançado {_hhmm(s['posted'])} | "
          f"a lançar {_hhmm(s['unposted'])} | sugestões {_hhmm(s['suggested'])}")
    return 0


def _ts_add(args, tsdb) -> int:
    """Apontamento manual; cliente resolvido pelo cadastro (não resolvido = texto cru)."""
    from datetime import date

    work_date = args.date or date.today().isoformat()
    client_id, text = tsdb.resolve_client(args.client)
    if client_id is None:
        print(f"aviso: cliente {text!r} não cadastrado — gravado como texto cru "
              "(cadastre pela UI ou adicione um alias)")
    project_id, project_text = _resolve_project(tsdb, client_id, args.project)
    try:
        entry_id = tsdb.add_entry(
            work_date=work_date, start_time=args.start, end_time=args.end,
            client_id=client_id, client_text="" if client_id is not None else text,
            project_id=project_id, project_text=project_text,
            description=args.desc, overtime=args.extra, comp_time=args.compensar,
        )
    except ValueError as e:
        print(f"erro: {e}")
        return 2
    mine = next(r for r in tsdb.list_entries(day=work_date) if r["id"] == entry_id)
    print(f"registrado #{entry_id}: {mine['work_date']} {mine['start_time']}-{mine['end_time']} "
          f"({_hhmm(mine['minutes'])}) {mine['client_name'] or mine['client_text'] or '-'}")
    return 0


def _resolve_project(tsdb, client_id: int | None, code: str) -> tuple[int | None, str]:
    """(project_id, project_text): o código casa com um projeto cadastrado do
    cliente resolvido, senão fica como texto cru."""
    text = tsdb.normalize_project_code(code)
    if client_id is not None and text:
        pid = tsdb.find_project(client_id, text)
        if pid is not None:
            return pid, ""
    return None, text


def _ts_suggest(args, tsdb) -> int:
    """Sugestão de fonte externa, idempotente por --key. Saída: UMA linha JSON
    para o chamador (mod do Claude Code) ler - result created/updated/skipped,
    id, o cliente como ficou gravado e, sem --project, o último código de OS
    usado para o cliente (dica para quem chama pedir a OS ao usuário)."""
    import json
    from datetime import date

    client_id, text = tsdb.resolve_client(args.client)
    client_text = "" if client_id is not None else tsdb.known_client_spelling(text)
    project_id, project_text = _resolve_project(tsdb, client_id, args.project)
    try:
        result, entry_id = tsdb.upsert_source_suggestion({
            "source_key": args.key.strip(),
            "work_date": args.date or date.today().isoformat(),
            "start_time": args.start, "end_time": args.end,
            "client_id": client_id, "client_text": client_text,
            "project_id": project_id, "project_text": project_text,
            "description": args.desc.strip(),
        }, origin=args.origin.strip())
    except ValueError as e:
        print(json.dumps({"error": str(e)}, ensure_ascii=False))
        return 2
    client = text if client_id is not None else client_text
    out = {"result": result, "id": entry_id, "client": client}
    if not args.project.strip():
        hist = next((h for k, h in tsdb.client_history().items()
                     if k.casefold() == client.casefold()), None)
        out["last_project"] = hist["projects"][0] if hist and hist["projects"] else ""
    print(json.dumps(out, ensure_ascii=False))
    return 0


def _ts_export(args, ts) -> int:
    """Exporta o mês para xlsx no layout da planilha de apontamento (#122)."""
    from datetime import date, datetime
    from pathlib import Path as _P

    from . import timesheet_xlsx

    month = args.month or date.today().strftime("%Y-%m")
    try:
        datetime.strptime(month, "%Y-%m")
    except ValueError:
        print(f"erro: mês inválido (use AAAA-MM): {month!r}")
        return 2
    dest = _P(args.out).expanduser() if args.out else (
        _P(ts.export_dir).expanduser() if ts.export_dir else None)
    try:
        out = timesheet_xlsx.export_month(month, dest)
    except ValueError as e:
        print(f"erro: {e}")
        return 1
    print(f"exportado: {out}")
    return 0


def _ts_import(args) -> int:
    """Importa o histórico da planilha (#125). Idempotente: reimportar não duplica."""
    from pathlib import Path as _P

    from . import timesheet_xlsx

    path = _P(args.xlsx).expanduser()
    if not path.exists():
        print(f"erro: planilha não encontrada: {path}")
        return 2
    try:
        report = timesheet_xlsx.import_workbook(path, dry_run=args.dry_run)
    except ValueError as e:
        print(f"erro: {e}")
        return 1
    print(report.summary())
    return 0


def _ts_backup(ts, tsdb) -> int:
    from pathlib import Path as _P

    if not tsdb._db_path().exists():
        print("nada para fazer backup — o banco ainda não existe.")
        return 1
    out = tsdb.backup(_P(ts.backup_dir).expanduser() if ts.backup_dir else None)
    if out is None:
        print("backup falhou — veja o log.")
        return 1
    print(f"backup gravado em {out}")
    return 0


def _utf8_out() -> None:
    """Força stdout em UTF-8: o console/pipe do Windows costuma ser cp1252, que
    estoura UnicodeEncodeError com qualquer caractere da transcrição fora do code
    page. Agentes (skill scriba-reunioes) leem UTF-8 sem drama."""
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
    except (AttributeError, OSError):
        pass


def _print_json(data) -> None:
    import json

    _utf8_out()
    print(json.dumps(data, ensure_ascii=False, indent=2))


def cmd_search(args) -> int:
    """`scribadev search`: lista as reuniões do índice (#10) que casam os filtros.
    `--json` é a saída p/ agentes (skill scriba-reunioes): registros completos com
    `id` (aceito pelo `show`) e `snippet` do trecho onde os termos casaram."""
    from .meetings_index import search

    results = search(
        query=" ".join(args.query) or None,
        participant=args.participant,
        client=args.client,
        since=args.since,
        until=args.until,
        status=(args.status or None),
        limit=args.limit,
        snippets=args.json,
    )
    if args.json:
        _print_json(results)
        return 0
    if not results:
        print("nenhuma reunião encontrada.")
        return 0
    for r in results:
        when = (r.get("started_at") or "")[:16].replace("T", " ")
        mins = (r.get("duration_s") or 0) // 60
        cli = f" · {r['client']}" if r.get("client") else ""
        dur = f"  [{mins} min]" if mins else ""
        print(f"{when or '?':16}  {r.get('title') or '(sem título)'}{cli}{dur}")
        pres = [p["name"] for p in r.get("participants", []) if p["kind"] == "present"]
        if pres:
            print(f"    presentes: {', '.join(pres)}")
        if r.get("export_path"):
            print(f"    {r['export_path']}")
    print(f"\n{len(results)} resultado(s)")
    return 0


def cmd_show(args) -> int:
    """`scribadev show`: imprime a nota de UMA reunião — resumo por padrão,
    `--transcript` p/ a transcrição completa, `--json` p/ a saída estruturada que a
    skill scriba-reunioes consome (meta + participantes + pendências + resumo).
    Aceita a pasta da gravação OU o id numérico que o `search --json` devolve."""
    import json

    from . import notes
    from .meetings_index import get_folder, split_note

    folder = Path(args.target)
    if not folder.is_dir() and str(args.target).isdigit():
        found = get_folder(int(args.target))
        if found:
            folder = Path(found)
    if not folder.is_dir():
        print(f"erro: pasta ou id de reunião não encontrado: {args.target}")
        return 2
    notas = folder / "notas.md"
    if not notas.exists():
        print(f"erro: {notas} não existe — a nota ainda não foi gerada (veja `scribadev summarize`)")
        return 1
    _utf8_out()
    md = notas.read_text(encoding="utf-8")
    summary, transcript = split_note(md)
    try:
        meta = json.loads((folder / "meta.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        meta = {}
    if args.json:
        presentes, mencionados = notes.parse_participants(md)
        state = notes.load_action_state(folder)
        items = [{**it, "state": state.get(it["key"], "open")}
                 for it in notes.parse_action_items(md)]
        dur = meta.get("duration_seconds")
        out = {
            "folder": str(folder),
            "title": (meta.get("title") or "").strip(),
            "client": (meta.get("client") or "").strip(),
            "meeting_title": (meta.get("meeting_title") or "").strip(),
            "started_at": meta.get("started_at") or "",
            "ended_at": meta.get("ended_at") or "",
            "duration_s": int(float(dur)) if dur else None,
            "status": meta.get("status") or "",
            "export_path": meta.get("export_path") or "",
            "participants": {
                "present": [{"name": n, "role": (r or "").strip()} for n, r in presentes.items()],
                "mentioned": list(mencionados),
            },
            "action_items": items,
            "summary": summary,
        }
        if args.transcript:
            out["transcript"] = transcript
        _print_json(out)
        return 0
    if args.transcript:
        print(transcript or "(a nota não tem a seção de transcrição completa)")
        return 0
    print(summary or md.strip())
    return 0


def _duracao_s(texto: str) -> float:
    """"10m" / "90s" / "1h" / "15" (minutos) -> segundos. ValueError se não entender."""
    t = (texto or "").strip().lower()
    mult = {"s": 1, "m": 60, "h": 3600}
    if t and t[-1] in mult:
        n, m = t[:-1], mult[t[-1]]
    else:
        n, m = t, 60
    valor = float(n.replace(",", "."))
    if valor <= 0:
        raise ValueError(texto)
    return valor * m


def _gravacao_em_andamento(rec_dir: Path) -> Path | None:
    """A pasta com status "recording" mais recente (pela data de início) ou None."""
    import json

    achadas = []
    for meta_path in rec_dir.rglob("meta.json"):
        try:
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        if meta.get("status") == "recording":
            achadas.append((meta.get("started_at") or "", meta_path.parent))
    return max(achadas, key=lambda x: x[0])[1] if achadas else None


def cmd_live(args) -> int:
    """`scribadev live`: a transcrição AO VIVO de uma call que ainda está gravando
    (os `<stream>.live.jsonl` que o helper da Apple escreve durante a call, os mesmos
    que a capa mostra), em ordem de tempo, com Você (mic) / Outros (loopback) e o
    vocabulário aplicado. Só lê: não toca no gravador nem no helper.

    É o que a skill scriba-reunioes usa para dar contexto/opinião no meio da call.
    Durante a call não existe nome de quem fala (a diarização é no fim) e o texto
    vem do modo rápido da Apple (troca ~2-3% das palavras vs. a nota final).

    rc: 0 ok (mesmo sem fala ainda) · 1 nenhuma gravação em andamento · 2 pasta
    inválida/duração inválida · 3 gravação sem transcrição ao vivo."""
    import json
    from datetime import datetime, timedelta

    from . import config
    from .live_tail import OUTROS, VOCE, LiveTail, corretor_do_vocabulario
    from .stt_apple import LIVE_SUFFIX

    janela = None
    if args.desde:
        try:
            janela = _duracao_s(args.desde)
        except ValueError:
            print(f"erro: duração inválida em --desde: {args.desde!r} (ex.: 10m, 90s, 1h)")
            return 2
    cfg = config.load()
    if args.pasta:
        folder = Path(args.pasta)
        if not folder.is_dir():
            print(f"erro: pasta de gravação não encontrada: {args.pasta}")
            return 2
    else:
        folder = _gravacao_em_andamento(cfg.output.resolved_recordings_dir())
        if folder is None:
            print("nenhuma call sendo gravada agora.")
            return 1
    try:
        meta = json.loads((folder / "meta.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        meta = {}
    if not any((folder / f"{s}{LIVE_SUFFIX}").exists() for s in (VOCE, OUTROS)):
        ligado = cfg.whisper.engine == "apple" and cfg.whisper.live
        if ligado:
            print("a transcrição ao vivo ainda não começou nesta gravação "
                  "(na 1ª vez o helper da Apple compila; tente de novo em alguns segundos).")
        else:
            print("esta gravação não tem transcrição ao vivo: ela só existe com o motor "
                  "'apple' e 'Transcrever ao vivo' ligados (Configurações > Transcrição).")
        return 3

    try:
        corretor = corretor_do_vocabulario(cfg.whisper.hotwords)
    except Exception:
        corretor = None   # vocabulário é enfeite: sem ele, o texto sai como veio
    tail = LiveTail(folder, corretor)
    tail.poll()

    try:
        inicio = datetime.fromisoformat(meta.get("started_at") or "")
    except ValueError:
        inicio = None
    gravando = meta.get("status") == "recording"
    if gravando and inicio is not None:
        decorrido = max(0.0, (datetime.now() - inicio).total_seconds())
    else:
        decorrido = max((ln.start for ln in tail.lines), default=0.0)
    corte = decorrido - janela if janela is not None else None

    quem = {VOCE: "Você", OUTROS: "Outros"}
    falas = []
    for ln in tail.lines:
        if corte is not None and ln.start < corte:
            continue
        texto = " ".join(t for t, _orig in ln.pieces) if ln.pieces else ln.text
        hora = (inicio + timedelta(seconds=ln.start)).strftime("%H:%M:%S") if inicio else None
        falas.append({"at": hora, "offset_s": round(ln.start, 1),
                      "who": quem.get(ln.stream, ln.stream), "text": texto})

    titulo = (meta.get("title") or meta.get("meeting_title") or "").strip()
    if args.json:
        _print_json({
            "folder": str(folder),
            "status": meta.get("status") or "",
            "recording": gravando,
            "title": titulo,
            "started_at": meta.get("started_at") or "",
            "elapsed_s": round(decorrido),
            "window_s": round(janela) if janela is not None else None,
            "lines": falas,
        })
        return 0
    _utf8_out()
    estado = "gravando" if gravando else (meta.get("status") or "?")
    cab = f"{titulo or folder.name} · {estado} · {int(decorrido // 60)} min"
    print(cab + (f" · últimos {args.desde}" if janela is not None else ""))
    if not falas:
        print("(ninguém falou nada ainda" + (" nesse intervalo)" if janela is not None else ")"))
        return 0
    for f in falas:
        quando = f["at"] or f"+{int(f['offset_s'] // 60):02d}:{int(f['offset_s'] % 60):02d}"
        print(f"[{quando}] {f['who']}: {f['text']}")
    return 0


def cmd_update(args) -> int:
    """`scribadev update`: checa a última versão no GitHub e, se for instalação via git,
    aplica com `git pull`. `--check` só informa, sem aplicar."""
    from . import updates

    latest = updates.latest_version()
    if latest is None:
        print("não consegui checar atualizações (sem internet ou GitHub indisponível).")
        return 1
    print(f"versão atual: {__version__}  ·  última publicada: {latest}")
    if not updates._is_newer(__version__, latest):
        print("Você já está na versão mais recente.")
        return 0
    print(f"Nova versão disponível: v{latest}")
    if args.check:
        if updates.is_git_install():
            print("  rode `scribadev update` (sem --check) para aplicar via git pull.")
        else:
            # instalador (#144) ou ZIP: o manifesto pode apontar o instalador do SO
            print("  baixe em: " + updates.download_url())
        return 0
    ok, msg = updates.apply_git_update()
    print(msg)
    return 0 if ok else 1


def main_tray() -> int:
    """Entry point do scribadev-tray.exe (sem console). Repassa os argumentos do
    atalho/autostart: o autostart usa `--minimized` (inicia só na bandeja); o atalho
    normal vem sem args e abre a janela na frente."""
    return main(["run", *sys.argv[1:]])


# ---------------------------------------------------------------- doctor ---

_OK, _WARN, _FAIL = "[OK]   ", "[AVISO]", "[FALHA]"


def _print(level: str, label: str, detail: str = "") -> None:
    print(f"{level} {label}" + (f" — {detail}" if detail else ""))


def cmd_wizard() -> int:
    """`scriba wizard`: abre o assistente de perfil sozinho (sem a bandeja)."""
    from PySide6.QtWidgets import QApplication

    from .qt import theme
    from .qt.wizard_ui import WizardWindow

    app = QApplication.instance() or QApplication([])
    theme.apply(app)
    win = WizardWindow(app=None, on_applied=app.quit, standalone=True)  # aplicar/fechar encerra
    win.show()
    app.exec()
    print("assistente encerrado — o prompt aplicado (se houver) vale na próxima ata.")
    return 0


def cmd_doctor(args) -> int:
    from . import config, util

    failures = 0

    # Python
    v = sys.version_info
    if v >= (3, 12):
        _print(_OK, "Python", f"{v.major}.{v.minor}.{v.micro}")
    else:
        _print(_FAIL, "Python", f"{v.major}.{v.minor} — ScribaDev precisa de 3.12+")
        failures += 1

    # Config
    try:
        cfg = config.load()
        _print(_OK, "Config", str(util.CONFIG_PATH))
        _print(_OK, "Notas exportadas para", str(cfg.output.resolved_export_dir()))
        _print(_OK, "Gravações em", str(cfg.output.resolved_recordings_dir()))
    except Exception as e:
        _print(_FAIL, "Config", str(e))
        failures += 1
        cfg = None

    # Instalação congelada (#142/#147): o wizard depende do pip EMBARCADO no bundle
    # (addons.install_to_addons) — se o build esquecer o collect_all("pip"), os
    # downloads da diarização/CUDA quebram silenciosamente. O doctor denuncia.
    from . import updates as _upd

    if _upd.is_frozen_install():
        from . import addons as _addons

        try:
            import pip  # noqa: F401 — coletado no bundle pelo spec do instalador

            _print(_OK, "pip embarcado (addons)", "wizard pode baixar componentes")
        except ImportError:
            _print(_FAIL, "pip embarcado (addons)", "ausente no bundle — rebuild do instalador")
            failures += 1
        d = _addons.addons_dir()
        abi = _addons.abi_dos_addons(d) if d.is_dir() else None
        if abi and abi != _addons.abi_atual():
            # o bootstrap IGNORA essa pasta (ela shadowaria o numpy do bundle e
            # derrubaria a transcrição); dizer "OK, existe" aqui seria mentira
            _print(_WARN, "Pasta de addons",
                   f"{d} — instalada p/ {abi}, este app é {_addons.abi_atual()}: "
                   "ignorada. Reinstale os componentes no wizard para ter diarização.")
        else:
            _print(_OK, "Pasta de addons",
                   f"{d} ({'existe' if d.is_dir() else 'ainda não criada'})")

    # Imports nativos — pyaudiowpatch/windows_toasts só existem (e só instalam,
    # pelos markers do #95) no Windows; fora dele são não-aplicáveis (#98)
    native = [
        ("faster_whisper", "transcrição"),
        ("ctranslate2", "motor do Whisper"),
    ]
    if sys.platform == "win32":
        native = [("pyaudiowpatch", "captura de áudio"), *native, ("windows_toasts", "notificações")]
    elif sys.platform == "darwin":
        native = [("sounddevice", "captura de áudio (CoreAudio)"), *native]
    for mod, why in native:
        try:
            __import__(mod)
            _print(_OK, f"import {mod}")
        except Exception as e:
            _print(_FAIL, f"import {mod}", f"({why}) {e}")
            failures += 1
    if sys.platform != "win32":
        if sys.platform != "darwin":
            _print(_OK, "import pyaudiowpatch", "não se aplica neste SO (captura é Windows-only por ora)")
        _print(_OK, "import windows_toasts", "não se aplica neste SO (toasts são Windows-only)")

    # GPU — CUDA no Windows/Linux; Metal via MLX no Apple Silicon (#104, M5)
    if sys.platform == "darwin":
        # reporta o caminho EFETIVO (a mesma regra do make_transcriber), não só o
        # que está instalado: um engine desviado p/ o faster-whisper saía como
        # "Metal" e escondia que a transcrição estava em CPU (#202)
        try:
            import platform as _platform

            from .stt_mlx import mlx_disponivel
            from .transcription import effective_engine

            arm = _platform.machine() == "arm64"
            if cfg:
                kind = effective_engine(cfg.whisper)
                engine_cfg = (cfg.whisper.engine or "local").strip().lower()
            else:
                kind = "mlx" if arm and mlx_disponivel() else "faster-whisper"
                engine_cfg = "local"
            if kind == "apple":
                from . import stt_apple

                ok, detalhe = stt_apple.check(cfg.whisper.language)
                ao_vivo = " · ao vivo ligado" if cfg.whisper.live else ""
                if ok:
                    _print(_OK, "Motor da Apple", f"transcrição pelo motor de fala do macOS ({detalhe}){ao_vivo}")
                else:
                    _print(_WARN, "Motor da Apple", f"indisponível ({detalhe}) — a transcrição cai para o Whisper")
            elif kind == "mlx":
                _print(_OK, "GPU (Metal/MLX)", "transcrição local acelerada no Apple Silicon")
            elif kind == "cloud":
                _print(_OK, "GPU (Metal/MLX)", "não se aplica: motor de transcrição = nuvem")
            elif arm and mlx_disponivel():
                _print(_WARN, "GPU (Metal/MLX)",
                       f"mlx-whisper instalado, mas engine = \"{engine_cfg}\" desvia a transcrição "
                       "para o faster-whisper em CPU (mais lenta) — engine = \"local\" usa o Metal")
            else:
                _print(_WARN, "GPU (Metal/MLX)",
                       "mlx-whisper indisponível — transcrição local em CPU (mais lenta)")
        except Exception as e:
            _print(_WARN, "GPU (Metal/MLX)", f"erro ao checar ({e})")
    else:
        try:
            util.bootstrap_cuda_dlls()
            import ctranslate2

            n = ctranslate2.get_cuda_device_count()
            if n > 0:
                _print(_OK, "GPU CUDA", f"{n} dispositivo(s) — transcrição acelerada")
            else:
                _print(_WARN, "GPU CUDA", "nenhuma — transcrição usará CPU (mais lenta)")
        except Exception as e:
            _print(_WARN, "GPU CUDA", f"indisponível ({e}) — transcrição usará CPU")

    # motor de transcrição (STT): local (Whisper) ou nuvem (Groq/OpenAI-compat)
    try:
        weng = (cfg.whisper.engine if cfg else "local").strip().lower()
        if weng == "cloud":
            from . import stt_cloud

            ok, msg = stt_cloud.test_connection(cfg.whisper)
            _print(_OK if ok else _WARN, "Transcrição (nuvem)", f"{cfg.whisper.cloud_model} — {msg}")
        else:
            _print(_OK, "Transcrição (local)", cfg.whisper.model if cfg else "large-v3-turbo")
    except Exception as e:
        _print(_WARN, "Transcrição", f"erro ao checar ({e})")

    # provider de IA do resumo (claude CLI / Ollama / OpenAI-compatível)
    try:
        prov = (cfg.summary.provider if cfg else "claude").strip().lower()
        if prov == "claude":
            cmd = util.claude_command()
            if cmd is None:
                _print(_WARN, "Resumo (claude CLI)", "claude não encontrado — resumo será pulado (transcrição funciona normal)")
            else:
                out = subprocess.run(cmd + ["-v"], capture_output=True, text=True, timeout=60)
                ver = (out.stdout or out.stderr).strip().splitlines()[0] if (out.stdout or out.stderr) else "?"
                _print(_OK, "Resumo (claude CLI)", ver)
        else:
            from . import ai

            ok, msg = ai.test_connection(cfg.summary)
            _print(_OK if ok else _WARN, f"Resumo ({prov})", msg)
    except Exception as e:
        _print(_WARN, "Resumo (IA)", f"erro ao checar o provider ({e})")

    # Apps monitorados — Windows lê o ConsentStore; macOS os process objects do
    # CoreAudio (#104 M4); nos demais SOs ainda não há detecção automática
    if sys.platform == "darwin":
        try:
            from . import mactitles
            from .detector import browser_patterns_from, patterns_from

            pats = patterns_from(cfg.detection) if cfg else ["teams"]
            _print(_OK, "Detecção de calls", f"via CoreAudio (apps: {', '.join(pats)})")
            bpats = browser_patterns_from(cfg.detection) if cfg else []
            if bpats:
                if mactitles.available():
                    _print(_OK, "Detecção no navegador",
                           f"{', '.join(bpats)} — permissão de Acessibilidade OK")
                else:
                    _print(_WARN, "Detecção no navegador",
                           "SEM a permissão de Acessibilidade (títulos invisíveis): calls no "
                           "navegador não são detectadas e a ata sai sem nome da reunião; apps "
                           "desktop (Teams/Zoom) funcionam normal. Conceda em Ajustes → "
                           "Privacidade e Segurança → Acessibilidade")
        except Exception as e:
            _print(_WARN, "Detecção de calls", f"erro ao checar ({e})")
    elif sys.platform != "win32":
        _print(_OK, "Detecção de calls", "não suportada neste SO ainda — use a gravação manual")
    else:
        try:
            from .detector import active_app, app_key_status, patterns_from

            pats = patterns_from(cfg.detection) if cfg else ["teams"]
            in_call = active_app(pats)
            for name, exists in app_key_status(pats).items():
                if name == in_call:
                    _print(_OK, f"Detecção {name}", "call ATIVA agora")
                elif exists:
                    _print(_OK, f"Detecção {name}", "chave do registro OK")
                else:
                    _print(_WARN, f"Detecção {name}", "sem chave ainda — entre numa call dele uma vez para o Windows criá-la")
        except Exception as e:
            _print(_FAIL, "Detecção de apps", str(e))
            failures += 1

        # Reuniões no navegador (Google Meet, Teams web...)
        try:
            from .detector import (
                browser_key_status,
                browser_patterns_from,
                desktop_names_from,
                title_patterns_from,
                web_service_label,
            )

            bpats = browser_patterns_from(cfg.detection) if cfg else []
            if bpats:
                desktop = desktop_names_from(cfg.detection)
                tpats = title_patterns_from(cfg.detection) if cfg else []
                svcs = ", ".join(dict.fromkeys(web_service_label(t, desktop) for t in tpats)) or "qualquer site com mic"
                ready = [b for b, ok in browser_key_status(bpats).items() if ok]
                if ready:
                    _print(_OK, "Detecção no navegador", f"{svcs} — via {', '.join(ready)}")
                else:
                    _print(_WARN, "Detecção no navegador", f"{svcs} — nenhum navegador usou o mic ainda; entre numa call (ex.: Meet) uma vez")
            else:
                _print(_OK, "Detecção no navegador", "desligada (browsers = \"\")")
        except Exception as e:
            _print(_WARN, "Detecção no navegador", str(e))

    # macOS (#104): segredos no Keychain + orientação de permissões. Os itens de
    # captura/detecção nativas entram aqui quando os marcos M3/M4 chegarem.
    if sys.platform == "darwin":
        if util.keychain_ok():
            _print(_OK, "Segredos (Keychain)", "chaveiro acessível — chaves de API ficam fora do config.toml")
        else:
            _print(_WARN, "Segredos (Keychain)",
                   "chaveiro inacessível (trancado? sessão SSH?) — chaves de API serão gravadas em texto plano")
        _print(_WARN, "Permissões do macOS",
               "captura exige Microfone e 'Gravação de Áudio do Sistema' (Ajustes → Privacidade e "
               "Segurança). Rodando de terminal/venv o pedido de áudio do sistema é NEGADO em "
               "silêncio — adicione o app do terminal manualmente no painel; sem isso o loopback "
               "grava zeros (só a sua voz entra na ata)")

    # Áudio — Windows: enumeração WASAPI (pyaudiowpatch); macOS: sonda sounddevice
    # (o loopback é o tap de sistema — o nome mostrado é o clock); senão n/a (#98)
    if sys.platform == "darwin":
        probe = util.run_audio_probe()
        if probe:
            _print(_OK, "Microfone padrão", probe.get("mic") or "?")
            _print(_OK, "Áudio do sistema", f"tap CoreAudio (clock: {probe.get('loopback') or '?'})")
        else:
            _print(_FAIL, "Dispositivos de áudio", "sonda de áudio falhou (veja o log)")
            failures += 1
    elif sys.platform != "win32":
        _print(_OK, "Dispositivos de áudio", "captura não suportada neste SO ainda (Windows-only)")
    else:
        try:
            import pyaudiowpatch as pyaudio

            p = pyaudio.PyAudio()
            try:
                mic = p.get_default_input_device_info()["name"]
                lb = p.get_default_wasapi_loopback()["name"]
            finally:
                p.terminate()
            _print(_OK, "Microfone padrão", mic)
            _print(_OK, "Loopback padrão", lb)
        except Exception as e:
            _print(_FAIL, "Dispositivos de áudio", str(e))
            failures += 1

    # Compressão do áudio guardado (ffmpeg): WAV cru -> opus/flac. Sem ele os arquivos
    # ficam gigantes (~1,3 GB/h); também decodifica áudio comprimido numa re-transcrição.
    keep = bool(cfg.audio.keep_audio) if cfg else False
    fmt = ((cfg.audio.archive_format if cfg else "opus") or "wav").strip().lower()
    lvl = util.ffmpeg_status(keep, fmt)
    if lvl == "ok":
        exe = util.ffmpeg_command()
        _print(_OK, "Compressão de áudio (ffmpeg)", f"no PATH: {exe[0] if exe else 'ffmpeg'}")
    elif lvl == "err":
        if sys.platform == "win32":
            hint = (f"AUSENTE no PATH do Windows — o áudio fica em WAV cru (~1,3 GB/h), não {fmt} (~20 MB/h). "
                    "Instale: winget install ffmpeg (entra no PATH do Windows sozinho — não é uma pasta do "
                    "ScribaDev), feche e reabra o app. Confira com: where ffmpeg")
        else:
            hint = (f"AUSENTE no PATH — o áudio fica em WAV cru (~1,3 GB/h), não {fmt} (~20 MB/h). "
                    "Instale pelo gerenciador do SO (ex.: apt install ffmpeg / brew install ffmpeg) "
                    "e confira com: which ffmpeg")
        _print(_FAIL, "Compressão de áudio (ffmpeg)", hint)
        failures += 1
    else:
        _print(_WARN, "Compressão de áudio (ffmpeg)",
               "ausente no PATH — necessário p/ compactar o áudio guardado e re-transcrever áudio comprimido")

    # Diarização
    if cfg and cfg.diarization.enabled:
        from . import components

        # mesma checagem do `components --check` e do smoke do CI (#196/#197): um
        # import interno quebrado (módulo fora do bundle) não é "falta o extra"
        ok_voices, detalhe = components.check_voices()
        if ok_voices:
            import torch

            from . import diarize as diarize_mod

            # a MESMA regra do diarize(): CUDA, senão Metal/MPS no Apple Silicon (#203), senão CPU
            gpu = diarize_mod.device_label(diarize_mod.pick_device(torch), torch)
            if cfg.diarization.hf_token:
                mode = "pergunta nº de participantes" if cfg.diarization.ask_speakers else "automático"
                _print(_OK, "Diarização", f"habilitada em {gpu}; modelo {cfg.diarization.model}; {mode}")
            else:
                _print(_WARN, "Diarização", "habilitada mas SEM token HF — configure na aba Gravação")
        else:
            if "falta o extra" in detalhe:
                detalhe += " — pip install -e .[diarization]"
            _print(_WARN, "Diarização", f"habilitada mas {detalhe}")
    else:
        _print(_OK, "Diarização", "desabilitada (participantes saem agrupados)")

    # PyTorch × GPU (#190): máquina com GPU NVIDIA e torch build CPU (`+cpu`, o
    # `pip install torch` a seco) roda a separação de vozes inteira em CPU sem
    # avisar - o log diz "cuda" (é só o faster-whisper). E VRAM de 4 GB ou menos
    # não é "lento": é travamento (#188) - mesma régua do wizard de 1º uso.
    if sys.platform != "darwin":
        from . import plat, sysprobe

        gpu_nv = plat.has_nvidia_gpu()
        try:
            import torch

            torch_v, cuda_ok = torch.__version__, bool(torch.cuda.is_available())
        except ImportError:
            torch_v, cuda_ok = None, None
        aviso = sysprobe.torch_cpu_build_warning(torch_v, gpu_nv, cuda_ok)
        if aviso:
            # em vermelho de propósito, mas não é "crítico": o app funciona (lento)
            _print(_FAIL, "PyTorch × GPU", aviso)
        elif torch_v:
            _print(_OK, "PyTorch", f"{torch_v} - CUDA {'disponível' if cuda_ok else 'indisponível (sem GPU NVIDIA)'}")
        if gpu_nv and cfg and cfg.diarization.enabled:
            vram_warn = sysprobe.diarization_vram_warning(sysprobe._nvidia_vram_mb())
            if vram_warn:
                _print(_WARN, "Diarização × VRAM", vram_warn)
    else:
        # Apple Silicon (#203): a separação de vozes vai de Metal (MPS) quando o
        # torch enxerga o backend; senão fica em CPU, e é bom saber ANTES da call
        try:
            import torch

            from . import diarize as diarize_mod

            mps = diarize_mod.pick_device(torch) == "mps"
            _print(_OK if mps else _WARN, "PyTorch",
                   f"{torch.__version__} - Metal (MPS) {'disponível' if mps else 'indisponível'}: "
                   f"separação de vozes {'na GPU' if mps else 'em CPU (mais lenta)'}")
        except ImportError:
            pass  # sem torch = sem diarização; a linha "Diarização" acima já disse

    # Atalhos com ícone quebrado (#192): repo movido na instalação por fonte
    if sys.platform == "win32":
        try:
            from . import shortcuts

            for lnk in shortcuts.stale_lnks():
                _print(_WARN, f"Atalho {lnk.parent.name}\\{lnk.name}",
                       "ícone aponta para arquivo inexistente (repositório movido?) - o app "
                       "conserta no próximo boot; ou rode: scribadev shortcut")
        except Exception as e:
            _print(_WARN, "Atalhos", f"erro ao checar ({e})")

    # Enrollment de voz (#1): vozes que o app já aprende a reconhecer
    try:
        from . import speakers

        n = len(speakers.load_store())
        if n:
            _print(_OK, "Vozes cadastradas", f"{n} pessoa(s) reconhecida(s) por voz (enrollment)")
    except Exception:
        pass

    # Cache do modelo Whisper
    try:
        model = cfg.whisper.model if cfg else "large-v3-turbo"
        hub = Path.home() / ".cache" / "huggingface" / "hub"
        cached = bool(list(hub.glob(f"models--*{model}*"))) if hub.exists() else False
        if cached:
            _print(_OK, "Modelo Whisper", f"{model} (em cache)")
        else:
            setup_script = "setup.ps1" if sys.platform == "win32" else "setup.sh"
            _print(_WARN, "Modelo Whisper", f"{model} ainda não baixado — baixa (~1,6 GB) na primeira transcrição ou no {setup_script}")
    except Exception as e:
        _print(_WARN, "Modelo Whisper", str(e))

    # Toast de teste
    if args.toast:
        try:
            from .notify import Notifier

            Notifier().test()
            if sys.platform == "win32":
                _print(_OK, "Toast", "notificação de teste disparada")
            elif sys.platform == "darwin":
                _print(_OK, "Toast", "notificação disparada via osascript — se não apareceu, habilite "
                                     "as notificações do 'Editor de Scripts' em Ajustes → Notificações")
            else:
                _print(_OK, "Toast", "no-op neste SO (toasts nativos ainda não suportados) — logado")
        except Exception as e:
            _print(_FAIL, "Toast", str(e))
            failures += 1

    print()
    if failures:
        print(f"{failures} problema(s) critico(s). Corrija antes de usar o scribadev run.")
        return 1
    print("Tudo pronto. Use: scribadev run  (ou scribadev autostart on)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
