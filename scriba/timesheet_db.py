"""Banco DURÁVEL do apontamento de horas (timesheet) — épico #118, fundação (#119).

Ao contrário do index.db (cache derivado e descartável — meetings_index.py), este
banco é FONTE DA VERDADE: apontamentos não se reconstroem de lugar nenhum. Daí as
regras deliberadamente OPOSTAS às do índice:
- migração de schema é INCREMENTAL por user_version — NUNCA dropa nada;
- versão futura (downgrade do app) aborta com erro claro em vez de tocar no arquivo;
- backup explícito via Connection.backup() com rotação — o banco vive fora do
  OneDrive (SQLite vivo em pasta sincronizada corrompe no meio do write); o
  backup, arquivo morto, pode ir para pasta sincronizada.

DORMÊNCIA (#126): importar este módulo não cria arquivo, pasta nem conexão. O
banco só nasce no primeiro connect() — que, com [timesheet].enabled = false,
nenhum ponto de integração do app chama.

Concorrência: app e CLI podem escrever ao mesmo tempo (WAL + busy_timeout);
o subprocesso de pipeline nunca toca aqui. Conexão por operação, sem cache.

DB: %LOCALAPPDATA%/ScribaDev/timesheet.db (sqlite3 da stdlib; zero dependência).
"""

from __future__ import annotations

import logging
import re
import sqlite3
import unicodedata
from contextlib import closing
from datetime import date, datetime
from pathlib import Path

from . import util

log = logging.getLogger("scriba.timesheet_db")

# Caminho do banco. None = resolvido dinamicamente de util.APP_DIR a cada conexão
# (mesmo racional do meetings_index.DB_PATH: isolar APP_DIR num teste já redireciona
# o banco). O boot do app aponta para cá o override de [timesheet].db_path.
DB_PATH = None
SCHEMA_VERSION = 4

_DDL_V1 = (
    """CREATE TABLE clients (
        id         INTEGER PRIMARY KEY,
        name       TEXT NOT NULL UNIQUE COLLATE NOCASE,
        active     INTEGER NOT NULL DEFAULT 1,
        created_at TEXT NOT NULL
    )""",
    """CREATE TABLE client_aliases (
        id        INTEGER PRIMARY KEY,
        client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,
        alias     TEXT NOT NULL UNIQUE COLLATE NOCASE
    )""",
    "CREATE INDEX ix_alias_client ON client_aliases(client_id)",
    """CREATE TABLE projects (
        id        INTEGER PRIMARY KEY,
        client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,
        code      TEXT NOT NULL,
        label     TEXT NOT NULL DEFAULT '',
        active    INTEGER NOT NULL DEFAULT 1,
        UNIQUE (client_id, code)
    )""",
    # client_id/client_text: quando o alias não resolve o nome vindo da IA, a linha
    # nasce com client_id NULL e o texto cru preservado (a UI oferece cadastrar).
    # minutes desnormalizado: totais por dia/mês viram SUM simples (recalculado aqui
    # em todo insert/update). meeting_started_at: chave ESTÁVEL de dedupe — a pasta
    # é renomeada pós-processamento e re-summarize muda título/cliente; started_at não.
    """CREATE TABLE entries (
        id                 INTEGER PRIMARY KEY,
        work_date          TEXT NOT NULL,
        start_time         TEXT NOT NULL,
        end_time           TEXT NOT NULL,
        minutes            INTEGER NOT NULL,
        client_id          INTEGER REFERENCES clients(id) ON DELETE SET NULL,
        client_text        TEXT NOT NULL DEFAULT '',
        project_id         INTEGER REFERENCES projects(id) ON DELETE SET NULL,
        project_text       TEXT NOT NULL DEFAULT '',
        description        TEXT NOT NULL DEFAULT '',
        overtime           INTEGER NOT NULL DEFAULT 0,
        location           TEXT NOT NULL DEFAULT '',
        posted             INTEGER NOT NULL DEFAULT 0,
        posted_at          TEXT,
        status             TEXT NOT NULL DEFAULT 'confirmed',
        origin             TEXT NOT NULL DEFAULT 'manual',
        meeting_folder     TEXT,
        meeting_started_at TEXT,
        created_at         TEXT NOT NULL,
        updated_at         TEXT NOT NULL
    )""",
    "CREATE INDEX ix_entries_date   ON entries(work_date)",
    "CREATE INDEX ix_entries_status ON entries(status)",
    "CREATE INDEX ix_entries_posted ON entries(posted)",
    # 1 reunião = no máx. 1 apontamento, garantido no banco (à prova de corrida
    # app+CLI). Sugestão rejeitada vira status='discarded' (não DELETE) justamente
    # para manter este índice ocupado e a sugestão não ressuscitar no reprocesso.
    """CREATE UNIQUE INDEX ux_entries_meeting ON entries(meeting_started_at)
        WHERE meeting_started_at IS NOT NULL""",
    """CREATE TABLE day_notes (
        work_date TEXT PRIMARY KEY,
        note      TEXT NOT NULL
    )""",
)

def _fold(raw: str) -> str:
    """Chave de comparação caixa E acento-insensível (v2, #125): normaliza
    espaços, decompõe NFD, descarta combinantes e casefolda - "Áurora",
    "aurora" e "ÁURORA" caem na mesma chave. Feita em Python: o NOCASE do
    SQLite só entende ASCII."""
    text = unicodedata.normalize("NFD", _norm(raw))
    return "".join(ch for ch in text if not unicodedata.combining(ch)).casefold()


def _migrate_v2(conn: sqlite3.Connection) -> None:
    """v2 (#125): alias acento-insensível. Nova coluna alias_norm (chave _fold)
    com backfill em Python; aliases REDUNDANTES do mesmo cliente (mesma chave)
    caem no backfill. Chave igual em clientes DIFERENTES é dado do usuário e é
    preservada (o resolve pega a mais antiga) - daí índice comum, não único; a
    unicidade de novos aliases é garantida em add_alias."""
    conn.execute(
        "ALTER TABLE client_aliases ADD COLUMN alias_norm TEXT NOT NULL DEFAULT ''")
    seen: set[tuple[int, str]] = set()
    for row in conn.execute(
            "SELECT id, client_id, alias FROM client_aliases ORDER BY id").fetchall():
        key = (row["client_id"], _fold(row["alias"]))
        if key in seen:
            conn.execute("DELETE FROM client_aliases WHERE id = ?", (row["id"],))
        else:
            seen.add(key)
            conn.execute("UPDATE client_aliases SET alias_norm = ? WHERE id = ?",
                         (key[1], row["id"]))
    conn.execute("CREATE INDEX ix_alias_norm ON client_aliases(alias_norm)")


# v3: sugestões vindas de fora do Scriba (ex.: o mod de horas do Claude Code, que
# aponta blocos de trabalho por demanda). source_key é a chave de dedupe delas, no
# mesmo papel do meeting_started_at das reuniões: 1 chave = no máx. 1 apontamento,
# e o descarte vira tombstone para o reenvio não ressuscitar a sugestão.
_DDL_V3 = (
    "ALTER TABLE entries ADD COLUMN source_key TEXT",
    """CREATE UNIQUE INDEX ux_entries_source ON entries(source_key)
        WHERE source_key IS NOT NULL""",
)

# v4: "horas a compensar" - trabalho fora do horário que vai para o banco de
# horas em vez de ser pago como extra. Flag irmã de overtime e EXCLUSIVA com ela
# (um apontamento é extra OU a compensar): as duas dividem a coluna "Extra" da
# grade e a coluna H da planilha.
_DDL_V4 = (
    "ALTER TABLE entries ADD COLUMN comp_time INTEGER NOT NULL DEFAULT 0",
)

# Migrações incrementais: {versão alvo: passos que levam da versão anterior até
# ela}. Cada passo é um SQL (DDL) ou um callable(conn) quando precisa de Python
# (ex.: backfill do alias_norm, que o SQLite não calcula).
_MIGRATIONS: dict[int, tuple] = {1: _DDL_V1, 2: (_migrate_v2,), 3: _DDL_V3, 4: _DDL_V4}

_ENTRY_STATUSES = ("suggested", "confirmed", "discarded")


def _db_path() -> Path:
    return DB_PATH if DB_PATH is not None else util.APP_DIR / "timesheet.db"


def apply_config(ts_cfg) -> None:
    """Aplica o override de caminho do banco ([timesheet].db_path).

    Chamado pelo app (#123) e pela CLI antes de qualquer operação; db_path vazio
    volta ao default dinâmico (util.APP_DIR / timesheet.db).
    """
    global DB_PATH
    DB_PATH = Path(ts_cfg.db_path).expanduser() if ts_cfg.db_path else None


# -- conexão + schema ---------------------------------------------------------

def connect() -> sqlite3.Connection:
    """Abre (criando na primeira vez) o banco do timesheet.

    É AQUI que o banco nasce — criação lazy, parte do contrato de dormência (#126):
    enquanto o módulo estiver desativado, nada chama connect() e nenhum arquivo
    aparece na máquina.
    """
    path = _db_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(path))
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON")
    conn.execute("PRAGMA busy_timeout = 5000")  # app + CLI escrevendo juntos
    conn.execute("PRAGMA journal_mode = WAL")
    try:
        _ensure_schema(conn)
    except Exception:
        conn.close()
        raise
    return conn


def _ensure_schema(conn: sqlite3.Connection) -> None:
    version = conn.execute("PRAGMA user_version").fetchone()[0]
    if version > SCHEMA_VERSION:
        # Downgrade do app sobre banco mais novo: dado primário, NUNCA dropar nem
        # adivinhar — aborta sem tocar no arquivo (oposto do meetings_index).
        raise RuntimeError(
            f"timesheet.db é de versão futura (v{version} > v{SCHEMA_VERSION}) — "
            "atualize o ScribaDev para usar o apontamento de horas"
        )
    for target in range(version + 1, SCHEMA_VERSION + 1):
        with conn:  # cada passo de migração é atômico
            for step in _MIGRATIONS[target]:
                step(conn) if callable(step) else conn.execute(step)
            conn.execute(f"PRAGMA user_version = {target}")


def _now() -> str:
    return datetime.now().isoformat(timespec="seconds")


# -- validação ----------------------------------------------------------------

def _check_date(work_date: str) -> str:
    try:
        datetime.strptime(work_date or "", "%Y-%m-%d")
    except ValueError:
        raise ValueError(f"data inválida (use AAAA-MM-DD): {work_date!r}") from None
    return work_date


def _minutes_between(start_time: str, end_time: str) -> int:
    """Duração start→end em minutos; exige HH:MM válidos e fim > início.

    Virada de meia-noite não é suportada aqui de propósito: o motor de sugestões
    clampa o fim em 23:59 antes de chegar ao banco, e entrada manual cruzando o
    dia são dois apontamentos.
    """
    for label, v in (("início", start_time), ("fim", end_time)):
        if not util.time_hhmm_ok(v or ""):
            raise ValueError(f"hora de {label} inválida (use HH:MM): {v!r}")
    t0 = datetime.strptime(start_time, "%H:%M")
    t1 = datetime.strptime(end_time, "%H:%M")
    mins = int((t1 - t0).total_seconds() // 60)
    if mins <= 0:
        raise ValueError(f"fim ({end_time}) deve ser depois do início ({start_time})")
    return mins


def _check_kind(overtime, comp_time) -> None:
    """Hora extra (paga) e hora a compensar (banco de horas) se excluem."""
    if overtime and comp_time:
        raise ValueError("o apontamento é hora extra OU hora a compensar, não os dois")


# -- apontamentos (entries) ---------------------------------------------------

def add_entry(*, work_date: str, start_time: str, end_time: str,
              client_id: int | None = None, client_text: str = "",
              project_id: int | None = None, project_text: str = "",
              description: str = "", overtime: bool = False,
              comp_time: bool = False, location: str = "", posted: bool = False, origin: str = "manual",
              status: str = "confirmed", meeting_folder: str | None = None,
              meeting_started_at: str | None = None) -> int:
    """Insere um apontamento e devolve o id. Valida data/horas; minutes é derivado.

    posted=True já nasce lançado (coluna J SIM do import do histórico, #125),
    com posted_at coerente."""
    _check_date(work_date)
    minutes = _minutes_between(start_time, end_time)
    _check_kind(overtime, comp_time)
    if status not in _ENTRY_STATUSES:
        raise ValueError(f"status inválido: {status!r}")
    now = _now()
    with closing(connect()) as conn, conn:
        cur = conn.execute(
            """INSERT INTO entries (work_date, start_time, end_time, minutes,
                   client_id, client_text, project_id, project_text, description,
                   overtime, comp_time, location, posted, posted_at, status, origin,
                   meeting_folder, meeting_started_at, created_at, updated_at)
               VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)""",
            (work_date, start_time, end_time, minutes, client_id, client_text,
             project_id, project_text, description, int(bool(overtime)),
             int(bool(comp_time)), location,
             int(bool(posted)), now if posted else None,
             status, origin, meeting_folder, meeting_started_at, now, now),
        )
        return cur.lastrowid


# Campos que update_entry aceita; qualquer outro é erro de programação (fail fast).
_UPDATABLE = {
    "work_date", "start_time", "end_time", "client_id", "client_text",
    "project_id", "project_text", "description", "overtime", "comp_time",
    "location", "posted", "status",
}


def update_entry(entry_id: int, **fields) -> bool:
    """Atualiza campos de um apontamento; recalcula minutes se data/hora mudou.

    Devolve False se o id não existe. posted=True/False mantém posted_at coerente.
    """
    unknown = set(fields) - _UPDATABLE
    if unknown:
        raise ValueError(f"campos não atualizáveis: {sorted(unknown)}")
    if "status" in fields and fields["status"] not in _ENTRY_STATUSES:
        raise ValueError(f"status inválido: {fields['status']!r}")
    if not fields:
        return False
    with closing(connect()) as conn, conn:
        row = conn.execute("SELECT * FROM entries WHERE id = ?", (entry_id,)).fetchone()
        if row is None:
            return False
        merged = dict(row) | fields
        _check_date(merged["work_date"])
        fields["minutes"] = _minutes_between(merged["start_time"], merged["end_time"])
        _check_kind(merged["overtime"], merged["comp_time"])
        for flag in ("overtime", "comp_time"):
            if flag in fields:
                fields[flag] = int(bool(fields[flag]))
        if "posted" in fields:
            fields["posted"] = int(bool(fields["posted"]))
            fields["posted_at"] = _now() if fields["posted"] else None
        fields["updated_at"] = _now()
        sets = ", ".join(f"{k} = ?" for k in fields)
        conn.execute(f"UPDATE entries SET {sets} WHERE id = ?",
                     (*fields.values(), entry_id))
        return True


def is_linked(entry: dict) -> bool:
    """Apontamento ligado a uma origem que reenvia (reunião ou fonte externa):
    não se apaga, se descarta - o tombstone segura o reprocesso/reenvio."""
    return bool(entry.get("meeting_started_at") or entry.get("source_key"))


def delete_entry(entry_id: int) -> bool:
    """Apaga um apontamento MANUAL. Linha ligada a reunião ou fonte externa não se
    apaga: use status='discarded' (o tombstone impede a sugestão de ressuscitar)."""
    with closing(connect()) as conn, conn:
        row = conn.execute(
            "SELECT meeting_started_at, source_key FROM entries WHERE id = ?", (entry_id,)
        ).fetchone()
        if row is None:
            return False
        if is_linked(dict(row)):
            raise ValueError(
                "apontamento vindo de reunião ou do Claude não se apaga - descarte a "
                "sugestão (status='discarded') para ela não voltar no reenvio"
            )
        conn.execute("DELETE FROM entries WHERE id = ?", (entry_id,))
        return True


def list_entries(*, month: str | None = None, day: str | None = None,
                 status: str | None = None, posted: bool | None = None,
                 client_id: int | None = None) -> list[dict]:
    """Apontamentos filtrados, ordenados por dia e hora de início.

    month = 'AAAA-MM'; day = 'AAAA-MM-DD'. Traz client_name e project_code
    resolvidos (JOIN) para lista/CLI não precisarem de segunda consulta.
    """
    where, args = [], []
    if month:
        where.append("e.work_date LIKE ?")
        args.append(f"{month}-%")
    if day:
        where.append("e.work_date = ?")
        args.append(day)
    if status:
        where.append("e.status = ?")
        args.append(status)
    if posted is not None:
        where.append("e.posted = ?")
        args.append(int(posted))
    if client_id is not None:
        where.append("e.client_id = ?")
        args.append(client_id)
    sql = (
        "SELECT e.*, c.name AS client_name, p.code AS project_code FROM entries e "
        "LEFT JOIN clients c ON c.id = e.client_id "
        "LEFT JOIN projects p ON p.id = e.project_id "
    )
    if where:
        sql += "WHERE " + " AND ".join(where) + " "
    sql += "ORDER BY e.work_date, e.start_time, e.id"
    with closing(connect()) as conn, conn:
        return [dict(r) for r in conn.execute(sql, args)]


def day_totals(month: str) -> dict[str, int]:
    """{'AAAA-MM-DD': minutos} do mês — só apontamentos confirmados contam."""
    with closing(connect()) as conn, conn:
        rows = conn.execute(
            """SELECT work_date, SUM(minutes) AS m FROM entries
               WHERE work_date LIKE ? AND status = 'confirmed'
               GROUP BY work_date""",
            (f"{month}-%",),
        )
        return {r["work_date"]: r["m"] for r in rows}


def month_summary(month: str) -> dict:
    """Totais do mês em minutos: total/posted/unposted (confirmados) + suggested."""
    with closing(connect()) as conn, conn:
        row = conn.execute(
            """SELECT
                 COALESCE(SUM(CASE WHEN status = 'confirmed' THEN minutes END), 0)                AS total,
                 COALESCE(SUM(CASE WHEN status = 'confirmed' AND posted = 1 THEN minutes END), 0) AS posted,
                 COALESCE(SUM(CASE WHEN status = 'confirmed' AND posted = 0 THEN minutes END), 0) AS unposted,
                 COALESCE(SUM(CASE WHEN status = 'suggested' THEN minutes END), 0)                AS suggested
               FROM entries WHERE work_date LIKE ?""",
            (f"{month}-%",),
        ).fetchone()
        return dict(row)


def set_posted(ids: list[int], posted: bool) -> int:
    """Marca/desmarca 'lançado no sistema de horas' em lote; devolve linhas afetadas."""
    if not ids:
        return 0
    marks = ",".join("?" * len(ids))
    with closing(connect()) as conn, conn:
        cur = conn.execute(
            f"UPDATE entries SET posted = ?, posted_at = ?, updated_at = ? "
            f"WHERE id IN ({marks})",
            (int(posted), _now() if posted else None, _now(), *ids),
        )
        return cur.rowcount


def confirm_and_post(ids: list[int]) -> int:
    """Consolida em lote: sugestão vira confirmada E lançada num gesto só - o
    checkbox do dia/linha na grade. Descartadas nunca ressuscitam por aqui."""
    if not ids:
        return 0
    marks = ",".join("?" * len(ids))
    with closing(connect()) as conn, conn:
        cur = conn.execute(
            f"UPDATE entries SET status = 'confirmed', posted = 1, posted_at = ?, "
            f"updated_at = ? WHERE id IN ({marks}) AND status != 'discarded'",
            (_now(), _now(), *ids),
        )
        return cur.rowcount


# -- sugestões (motor chega na #120; aqui vive a regra de upsert/dedupe) -------

def upsert_suggestion(rec: dict) -> str:
    """Cria/atualiza a sugestão de apontamento de UMA reunião. Núcleo do dedupe.

    Regra do reprocesso: linha inexistente → INSERT status='suggested' ('created');
    ainda 'suggested' → atualiza horários/cliente/descrição, a IA pode ter corrigido
    ('updated'); 'confirmed'/'discarded' → não toca, dado do usuário vence a IA
    ('skipped'). Idempotente e à prova de corrida (índice único parcial).
    """
    key = rec.get("meeting_started_at")
    if not key:
        raise ValueError("sugestão sem meeting_started_at (chave de dedupe)")
    _check_date(rec["work_date"])
    minutes = _minutes_between(rec["start_time"], rec["end_time"])
    now = _now()
    with closing(connect()) as conn, conn:
        row = conn.execute(
            "SELECT id, status FROM entries WHERE meeting_started_at = ?", (key,)
        ).fetchone()
        if row is None:
            try:
                conn.execute(
                    """INSERT INTO entries (work_date, start_time, end_time, minutes,
                           client_id, client_text, project_id, project_text,
                           description, status, origin, meeting_folder,
                           meeting_started_at, created_at, updated_at)
                       VALUES (?,?,?,?,?,?,?,?,?,'suggested','scriba',?,?,?,?)""",
                    (rec["work_date"], rec["start_time"], rec["end_time"], minutes,
                     rec.get("client_id"), rec.get("client_text", ""),
                     rec.get("project_id"), rec.get("project_text", ""),
                     rec.get("description", ""), rec.get("meeting_folder"),
                     key, now, now),
                )
            except sqlite3.IntegrityError:
                # corrida app+CLI: alguém inseriu entre o SELECT e o INSERT
                return "skipped"
            return "created"
        if row["status"] != "suggested":
            return "skipped"
        conn.execute(
            """UPDATE entries SET work_date = ?, start_time = ?, end_time = ?,
                   minutes = ?, client_id = ?, client_text = ?, description = ?,
                   meeting_folder = ?, updated_at = ?
               WHERE id = ?""",
            (rec["work_date"], rec["start_time"], rec["end_time"], minutes,
             rec.get("client_id"), rec.get("client_text", ""),
             rec.get("description", ""), rec.get("meeting_folder"), now, row["id"]),
        )
        return "updated"


def upsert_source_suggestion(rec: dict, origin: str) -> tuple[str, int | None]:
    """Cria/atualiza a sugestão de UMA unidade de trabalho de fonte externa
    (rec['source_key'], ex.: um bloco de trabalho do Claude Code numa demanda).

    Mesma regra do upsert_suggestion: inexistente → INSERT status='suggested'
    ('created'); ainda 'suggested' → atualiza horários/cliente/projeto/descrição,
    o bloco cresceu ou ganhou OS ('updated'); 'confirmed'/'discarded' → não toca,
    dado do usuário vence ('skipped'). Devolve também o id da linha (None só na
    corrida de INSERT perdida, que é resolvida como 'skipped').
    """
    key = rec.get("source_key")
    if not key:
        raise ValueError("sugestão sem source_key (chave de dedupe)")
    if not origin:
        raise ValueError("sugestão sem origem")
    _check_date(rec["work_date"])
    minutes = _minutes_between(rec["start_time"], rec["end_time"])
    now = _now()
    values = (rec["work_date"], rec["start_time"], rec["end_time"], minutes,
              rec.get("client_id"), rec.get("client_text", ""),
              rec.get("project_id"), rec.get("project_text", ""),
              rec.get("description", ""))
    with closing(connect()) as conn, conn:
        row = conn.execute(
            "SELECT id, status FROM entries WHERE source_key = ?", (key,)
        ).fetchone()
        if row is None:
            try:
                cur = conn.execute(
                    """INSERT INTO entries (work_date, start_time, end_time, minutes,
                           client_id, client_text, project_id, project_text,
                           description, status, origin, source_key,
                           created_at, updated_at)
                       VALUES (?,?,?,?,?,?,?,?,?,'suggested',?,?,?,?)""",
                    (*values, origin, key, now, now),
                )
            except sqlite3.IntegrityError:
                return "skipped", None
            return "created", cur.lastrowid
        if row["status"] != "suggested":
            return "skipped", row["id"]
        conn.execute(
            """UPDATE entries SET work_date = ?, start_time = ?, end_time = ?,
                   minutes = ?, client_id = ?, client_text = ?, project_id = ?,
                   project_text = ?, description = ?, updated_at = ?
               WHERE id = ?""",
            (*values, now, row["id"]),
        )
        return "updated", row["id"]


# -- clientes, aliases e projetos ---------------------------------------------

def _norm(raw: str) -> str:
    """Normalização de comparação: apara e colapsa espaços (caixa fica p/ NOCASE)."""
    return " ".join((raw or "").split())


def resolve_client(raw: str) -> tuple[int | None, str]:
    """Casa um nome cru (da IA ou digitado) com o cadastro.

    Devolve (id, nome canônico) quando resolve — por clients.name ou por alias,
    ambos caixa E acento-insensíveis pela chave _fold (v2, #125: "Áurora" casa
    "aurora") — e (None, texto normalizado) quando não; o texto cru preservado
    é o que a UI mostra com a oferta de cadastrar cliente/alias.
    """
    text = _norm(raw)
    if not text:
        return None, ""
    key = _fold(text)
    with closing(connect()) as conn, conn:
        # nome canônico: comparação _fold em Python (a tabela é pequena e o
        # NOCASE do SQLite não enxerga acento)
        row = next((r for r in conn.execute(
            "SELECT id, name FROM clients WHERE active = 1 ORDER BY id")
            if _fold(r["name"]) == key), None)
        if row is None:
            row = conn.execute(
                """SELECT c.id, c.name FROM client_aliases a
                   JOIN clients c ON c.id = a.client_id
                   WHERE a.alias_norm = ? AND c.active = 1
                   ORDER BY a.id""",
                (key,),
            ).fetchone()
        if row is None:
            return None, text
        return row["id"], row["name"]


def add_client(name: str) -> int:
    """Cadastra um cliente canônico; idempotente por nome (chave _fold: caixa e
    acento-insensível - cadastrar "Aurora" com "Áurora" existente NÃO duplica)."""
    text = _norm(name)
    if not text:
        raise ValueError("nome de cliente vazio")
    key = _fold(text)
    with closing(connect()) as conn, conn:
        row = next((r for r in conn.execute(
            "SELECT id, name FROM clients ORDER BY id")
            if _fold(r["name"]) == key), None)
        if row is not None:
            return row["id"]
        cur = conn.execute(
            "INSERT INTO clients (name, created_at) VALUES (?, ?)", (text, _now())
        )
        return cur.lastrowid


def add_alias(client_id: int, alias: str) -> int:
    """Liga uma grafia alternativa a um cliente; idempotente para o MESMO cliente,
    erro (IntegrityError) se um alias equivalente (chave _fold: caixa e acento-
    insensível) já pertence a outro."""
    text = _norm(alias)
    if not text:
        raise ValueError("alias vazio")
    key = _fold(text)
    with closing(connect()) as conn, conn:
        row = conn.execute(
            "SELECT id, client_id FROM client_aliases WHERE alias_norm = ? "
            "ORDER BY id", (key,)
        ).fetchone()
        if row is not None:
            if row["client_id"] != client_id:
                raise sqlite3.IntegrityError(
                    f"alias {text!r} já pertence ao cliente id={row['client_id']}"
                )
            return row["id"]
        cur = conn.execute(
            "INSERT INTO client_aliases (client_id, alias, alias_norm) VALUES (?, ?, ?)",
            (client_id, text, key),
        )
        return cur.lastrowid


def rename_client(client_id: int, name: str) -> None:
    """Renomeia um cliente canônico (aliases e apontamentos seguem pelo id)."""
    text = _norm(name)
    if not text:
        raise ValueError("nome de cliente vazio")
    with closing(connect()) as conn, conn:
        cur = conn.execute("UPDATE clients SET name = ? WHERE id = ?", (text, client_id))
        if cur.rowcount == 0:
            raise ValueError(f"cliente id={client_id} não existe")


def set_client_active(client_id: int, active: bool) -> None:
    """Ativa/desativa um cliente (desativado sai dos combos e do resolve_client;
    os apontamentos históricos continuam apontando para ele)."""
    with closing(connect()) as conn, conn:
        conn.execute("UPDATE clients SET active = ? WHERE id = ?",
                     (int(bool(active)), client_id))


def known_client_names() -> list[str]:
    """Nomes para os combos de cliente da UI: canônicos ativos do cadastro + os
    textos crus distintos já usados em apontamentos (IA/digitados, ainda sem
    cadastro) - senão o combo nasce vazio até o usuário cadastrar tudo à mão."""
    with closing(connect()) as conn, conn:
        rows = conn.execute(
            """SELECT name FROM clients WHERE active = 1
               UNION
               SELECT DISTINCT client_text FROM entries
               WHERE client_text != '' AND status != 'discarded'
               ORDER BY 1 COLLATE NOCASE"""
        )
        return [r[0] for r in rows]


def known_client_spelling(raw: str) -> str:
    """Grafia já usada para um cliente não cadastrado: casa `raw` (chave _fold)
    com known_client_names e devolve a grafia existente ("Simpar" → "SIMPAR"),
    senão o texto normalizado. Evita que a mesma empresa vire duas no combo e
    no export só por caixa/acento."""
    text = _norm(raw)
    key = _fold(text)
    return next((n for n in known_client_names() if _fold(n) == key), text)


def client_history() -> dict[str, dict]:
    """Histórico por cliente para o pré-preenchimento da UI (#118): projetos e
    descrições já usados em apontamentos, MAIS RECENTES PRIMEIRO.

    Chaves = nome exibido do cliente (canônico quando resolvido, senão o texto
    cru), na ordem de recência - a primeira chave é o último cliente usado. Vale
    para cliente ainda sem cadastro: a inteligência vem do que o usuário já
    apontou, não do cadastro. Projetos CADASTRADOS sem uso entram no fim da
    lista; descartados ficam de fora; dedupe NOCASE.
    """
    with closing(connect()) as conn, conn:
        rows = conn.execute(
            """SELECT COALESCE(c.name, e.client_text) AS cname,
                      COALESCE(p.code, e.project_text) AS pcode,
                      e.description AS descr,
                      MAX(e.id) AS recency
               FROM entries e
               LEFT JOIN clients c ON c.id = e.client_id
               LEFT JOIN projects p ON p.id = e.project_id
               WHERE e.status != 'discarded'
                 AND COALESCE(c.name, e.client_text) != ''
               GROUP BY cname COLLATE NOCASE, pcode COLLATE NOCASE,
                        descr COLLATE NOCASE
               ORDER BY recency DESC"""
        )
        hist: dict[str, dict] = {}
        for r in rows:
            name = _norm(r["cname"])
            entry = next((h for k, h in hist.items() if k.casefold() == name.casefold()),
                         None)
            if entry is None:
                entry = hist.setdefault(name, {"projects": [], "descriptions": []})
            code, descr = _norm(r["pcode"] or ""), (r["descr"] or "").strip()
            if code and code.casefold() not in (x.casefold() for x in entry["projects"]):
                entry["projects"].append(code)
            if descr and len(entry["descriptions"]) < 15 and \
                    descr.casefold() not in (x.casefold() for x in entry["descriptions"]):
                entry["descriptions"].append(descr)
        for r in conn.execute(
                """SELECT c.name AS cname, p.code AS pcode FROM projects p
                   JOIN clients c ON c.id = p.client_id
                   WHERE p.active = 1 AND c.active = 1"""):
            name = _norm(r["cname"])
            entry = next((h for k, h in hist.items() if k.casefold() == name.casefold()),
                         None)
            if entry is None:
                entry = hist.setdefault(name, {"projects": [], "descriptions": []})
            if r["pcode"].casefold() not in (x.casefold() for x in entry["projects"]):
                entry["projects"].append(r["pcode"])
        return hist


def list_clients(active_only: bool = True) -> list[dict]:
    sql = "SELECT * FROM clients"
    if active_only:
        sql += " WHERE active = 1"
    sql += " ORDER BY name COLLATE NOCASE"
    with closing(connect()) as conn, conn:
        return [dict(r) for r in conn.execute(sql)]


def list_aliases(client_id: int) -> list[dict]:
    with closing(connect()) as conn, conn:
        return [dict(r) for r in conn.execute(
            "SELECT * FROM client_aliases WHERE client_id = ? ORDER BY alias COLLATE NOCASE",
            (client_id,),
        )]


def merge_client(src_id: int, dst_id: int) -> None:
    """Funde src em dst: re-aponta apontamentos, aliases e projetos, registra o
    nome antigo como alias do destino e remove o cliente src."""
    if src_id == dst_id:
        raise ValueError("origem e destino da mesclagem são o mesmo cliente")
    with closing(connect()) as conn, conn:
        src = conn.execute("SELECT name FROM clients WHERE id = ?", (src_id,)).fetchone()
        dst = conn.execute("SELECT id FROM clients WHERE id = ?", (dst_id,)).fetchone()
        if src is None or dst is None:
            raise ValueError("cliente de origem ou destino não existe")
        conn.execute("UPDATE entries SET client_id = ? WHERE client_id = ?",
                     (dst_id, src_id))
        conn.execute("UPDATE client_aliases SET client_id = ? WHERE client_id = ?",
                     (dst_id, src_id))
        # projeto com mesmo código (normalizado) no destino: os apontamentos passam
        # para o do destino ANTES de o do src cair - senão o cascade do cliente
        # apagaria o projeto e o SET NULL deixaria os apontamentos sem OS
        for p in conn.execute("SELECT id, code FROM projects WHERE client_id = ?",
                              (src_id,)).fetchall():
            twin = _find_project(conn, dst_id, p["code"])
            if twin is not None:
                conn.execute("UPDATE entries SET project_id = ? WHERE project_id = ?",
                             (twin["id"], p["id"]))
                conn.execute("DELETE FROM projects WHERE id = ?", (p["id"],))
            else:
                conn.execute("UPDATE projects SET client_id = ? WHERE id = ?",
                             (dst_id, p["id"]))
        # nome antigo vira alias do destino - só se um equivalente (chave _fold)
        # ainda não existir (os aliases do src acabaram de ser re-apontados)
        key = _fold(src["name"])
        if conn.execute("SELECT 1 FROM client_aliases WHERE alias_norm = ?",
                        (key,)).fetchone() is None:
            conn.execute(
                "INSERT INTO client_aliases (client_id, alias, alias_norm) "
                "VALUES (?, ?, ?)", (dst_id, src["name"], key))
        conn.execute("DELETE FROM clients WHERE id = ?", (src_id,))


_PROJECT_PREFIX = re.compile(r"^(?:OC|OS|GAP)\s*[-:#.nº°]*\s*(\d+)$", re.IGNORECASE)


def normalize_project_code(raw: str) -> str:
    """Código de OS/GAP como fica no cadastro: só o número quando o texto é um
    prefixo conhecido + número ("OC 20933", "os: 20933" → "20933"); texto livre
    ("Relatório de Cubagem") fica como veio, só com os espaços normalizados."""
    text = _norm(raw)
    m = _PROJECT_PREFIX.match(text)
    return m.group(1) if m else text


def _find_project(conn: sqlite3.Connection, client_id: int, code: str):
    """Projeto do cliente com o código (normalizado, sem caixa), ou None."""
    key = normalize_project_code(code).casefold()
    return next((r for r in conn.execute(
        "SELECT * FROM projects WHERE client_id = ? ORDER BY id", (client_id,))
        if normalize_project_code(r["code"]).casefold() == key), None)


def add_project(client_id: int, code: str, label: str = "") -> int:
    """Cadastra um código de OS/GAP do cliente; idempotente por (cliente, código
    normalizado - "OC 20933" e "20933" são o mesmo projeto)."""
    text = normalize_project_code(code)
    if not text:
        raise ValueError("código de projeto vazio")
    with closing(connect()) as conn, conn:
        row = _find_project(conn, client_id, text)
        if row is not None:
            return row["id"]
        cur = conn.execute(
            "INSERT INTO projects (client_id, code, label) VALUES (?, ?, ?)",
            (client_id, text, label),
        )
        return cur.lastrowid


def find_project(client_id: int, code: str) -> int | None:
    """id do projeto do cliente com esse código (normalizado), ou None."""
    with closing(connect()) as conn, conn:
        row = _find_project(conn, client_id, code)
        return row["id"] if row is not None else None


def set_project_active(project_id: int, active: bool) -> None:
    """Ativa/desativa uma OS (desativada sai dos combos e do preenchimento
    automático; os apontamentos históricos continuam apontando para ela)."""
    with closing(connect()) as conn, conn:
        conn.execute("UPDATE projects SET active = ? WHERE id = ?",
                     (int(bool(active)), project_id))


# -- vínculo dos apontamentos ao cadastro ----------------------------------------

def _client_index(conn: sqlite3.Connection) -> dict[str, int]:
    """{chave _fold: client_id} de nomes canônicos e aliases dos clientes ativos
    (nome vence alias; entre aliases iguais, o mais antigo - regra do resolve)."""
    index: dict[str, int] = {}
    for r in conn.execute(
            """SELECT a.alias_norm AS k, a.client_id AS id FROM client_aliases a
               JOIN clients c ON c.id = a.client_id WHERE c.active = 1
               ORDER BY a.id DESC"""):
        index[r["k"]] = r["id"]
    for r in conn.execute("SELECT id, name FROM clients WHERE active = 1 ORDER BY id DESC"):
        index[_fold(r["name"])] = r["id"]
    return index


def _link_entries(conn: sqlite3.Connection, ids=None) -> tuple[int, list[tuple[int, str]]]:
    """Liga apontamentos em texto cru ao cadastro: cliente cujo texto resolve
    (nome ou alias) ganha client_id; com o cliente ligado, o projeto em texto
    vira projeto DESSE cliente (cadastrado na hora se ainda não existe) - é assim
    que a base de OS por cliente se forma a partir do uso. Texto que não resolve
    fica como está. Descartados não entram. Devolve (linhas alteradas,
    [(client_id, código)] dos projetos criados)."""
    sql = ("SELECT id, client_id, client_text, project_id, project_text FROM entries "
           "WHERE status != 'discarded' AND ((client_id IS NULL AND client_text != '') "
           "OR (project_id IS NULL AND project_text != ''))")
    args: list = []
    if ids is not None:
        ids = list(ids)
        if not ids:
            return 0, []
        sql += f" AND id IN ({','.join('?' * len(ids))})"
        args = ids
    index = _client_index(conn)
    changed, created = 0, []
    for r in conn.execute(sql, args).fetchall():
        cid = r["client_id"] or index.get(_fold(r["client_text"]))
        if cid is None:
            continue
        sets = {}
        if r["client_id"] is None:
            sets.update(client_id=cid, client_text="")
        code = normalize_project_code(r["project_text"])
        if r["project_id"] is None and code:
            row = _find_project(conn, cid, code)
            if row is None:
                pid = conn.execute(
                    "INSERT INTO projects (client_id, code, label) VALUES (?, ?, '')",
                    (cid, code)).lastrowid
                created.append((cid, code))
            else:
                pid = row["id"]
            sets.update(project_id=pid, project_text="")
        if sets:
            sets["updated_at"] = _now()
            conn.execute(f"UPDATE entries SET {', '.join(f'{k} = ?' for k in sets)} "
                         "WHERE id = ?", (*sets.values(), r["id"]))
            changed += 1
    return changed, created


def link_entries(ids=None) -> int:
    """Liga ao cadastro os apontamentos em texto cru (todos, ou só `ids`).
    Chamado depois de cadastrar/mesclar cliente e ao aceitar sugestões."""
    with closing(connect()) as conn, conn:
        return _link_entries(conn, ids)[0]


def seed_registry(dry_run: bool = False) -> dict:
    """Monta o cadastro a partir do HISTÓRICO: cada cliente em texto cru vira um
    cliente cadastrado (grafias que só diferem em caixa/acento são o mesmo; vale
    a grafia mais usada), e os apontamentos são ligados a ele e às suas OS.
    Descartados não geram cliente (pastas soltas que o mod mandou e você
    descartou não poluem o cadastro). Grafias realmente diferentes ("Usina
    Coruripe") viram clientes separados: junte com "Mesclar em…".

    dry_run=True calcula o relatório e desfaz tudo. Devolve {"clients": [nomes
    criados], "projects": [(cliente, código)], "entries": linhas ligadas}."""
    with closing(connect()) as conn:
        try:
            index = _client_index(conn)
            spellings: dict[str, dict[str, int]] = {}
            for r in conn.execute(
                    """SELECT client_text, COUNT(*) AS n FROM entries
                       WHERE client_id IS NULL AND client_text != ''
                         AND status != 'discarded'
                       GROUP BY client_text"""):
                text = _norm(r["client_text"])
                key = _fold(text)
                if key and key not in index:
                    counts = spellings.setdefault(key, {})
                    counts[text] = counts.get(text, 0) + r["n"]
            names = []
            for counts in spellings.values():
                # grafia mais usada; empate → a primeira em ordem alfabética
                name = min(counts, key=lambda s: (-counts[s], s))
                conn.execute("INSERT INTO clients (name, created_at) VALUES (?, ?)",
                             (name, _now()))
                names.append(name)
            linked, created = _link_entries(conn)
            cnames = {r["id"]: r["name"] for r in conn.execute("SELECT id, name FROM clients")}
            report = {"clients": sorted(names, key=str.casefold),
                      "projects": sorted(((cnames[c], code) for c, code in created),
                                         key=lambda x: (x[0].casefold(), x[1])),
                      "entries": linked}
            if dry_run:
                conn.rollback()
            else:
                conn.commit()
            return report
        except Exception:
            conn.rollback()
            raise


def list_projects(client_id: int | None = None, active_only: bool = True) -> list[dict]:
    where, args = [], []
    if client_id is not None:
        where.append("client_id = ?")
        args.append(client_id)
    if active_only:
        where.append("active = 1")
    sql = "SELECT * FROM projects"
    if where:
        sql += " WHERE " + " AND ".join(where)
    sql += " ORDER BY code"
    with closing(connect()) as conn, conn:
        return [dict(r) for r in conn.execute(sql, args)]


# -- dias especiais (feriado, férias...) ---------------------------------------

def set_day_note(work_date: str, note: str) -> None:
    """Marca/desmarca um dia especial (note vazio remove)."""
    _check_date(work_date)
    with closing(connect()) as conn, conn:
        if _norm(note):
            conn.execute(
                "INSERT INTO day_notes (work_date, note) VALUES (?, ?) "
                "ON CONFLICT(work_date) DO UPDATE SET note = excluded.note",
                (work_date, _norm(note)),
            )
        else:
            conn.execute("DELETE FROM day_notes WHERE work_date = ?", (work_date,))


def day_notes_month(month: str) -> dict[str, str]:
    with closing(connect()) as conn, conn:
        rows = conn.execute(
            "SELECT work_date, note FROM day_notes WHERE work_date LIKE ? ORDER BY work_date",
            (f"{month}-%",),
        )
        return {r["work_date"]: r["note"] for r in rows}


# -- backup ---------------------------------------------------------------------

def backup_daily(ts_cfg) -> Path | None:
    """Backup no máximo 1x por dia (chave `timesheet_last_backup` no state.json,
    mesmo padrão de last_update_check). Devolve o caminho quando rodou; None
    quando já estava em dia, o banco não existe (dormência) ou falhou."""
    today = date.today().isoformat()
    if util.read_state().get("timesheet_last_backup") == today:
        return None
    dest = Path(ts_cfg.backup_dir).expanduser() if ts_cfg.backup_dir else None
    out = backup(dest)
    if out is not None:
        util.update_state(timesheet_last_backup=today)
    return out


def backup(dest_dir: Path | None = None, keep: int = 10) -> Path | None:
    """Snapshot consistente do banco via Connection.backup() + rotação.

    Devolve o caminho gerado, ou None se não há banco (módulo dormente — nunca
    criar arquivo aqui) ou se algo falhou (loga e segue: backup não pode derrubar
    o boot do app). Um arquivo por dia (timesheet-AAAA-MM-DD.db); o do próprio
    dia é reescrito. dest_dir pode apontar para OneDrive: arquivo morto é seguro.
    """
    src_path = _db_path()
    if not src_path.exists():
        return None
    dest = Path(dest_dir) if dest_dir else util.APP_DIR / "backups"
    try:
        dest.mkdir(parents=True, exist_ok=True)
        out = dest / f"timesheet-{date.today().isoformat()}.db"
        with closing(connect()) as src, closing(sqlite3.connect(str(out))) as dst:
            src.backup(dst)
        # rotação: mantém os `keep` mais novos (nome = data, ordena lexicográfico)
        old = sorted(dest.glob("timesheet-*.db"))[:-keep] if keep > 0 else []
        for f in old:
            try:
                f.unlink()
            except OSError:
                log.warning("backup: não consegui remover %s", f)
        return out
    except Exception:
        log.exception("backup do timesheet.db falhou")
        return None
