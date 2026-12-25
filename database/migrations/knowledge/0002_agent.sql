CREATE TABLE agent_tasks (
    id           TEXT PRIMARY KEY,
    instruction  TEXT NOT NULL,
    goal         TEXT NOT NULL,
    plan         TEXT NOT NULL,
    status       TEXT NOT NULL CHECK (status IN (
                     'awaiting_plan_approval','running','awaiting_action_approval',
                     'completed','failed','cancelled')),
    current_step INTEGER NOT NULL DEFAULT 0,
    options      TEXT NOT NULL DEFAULT '{}',
    state        TEXT NOT NULL DEFAULT '{}',
    result       TEXT NOT NULL DEFAULT '',
    created_at   TEXT NOT NULL,
    updated_at   TEXT NOT NULL
);
CREATE TABLE agent_actions (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    task_id         TEXT NOT NULL REFERENCES agent_tasks(id) ON DELETE CASCADE,
    step            INTEGER NOT NULL,
    tool            TEXT NOT NULL,
    arguments       TEXT NOT NULL,
    reason          TEXT NOT NULL DEFAULT '',
    approval_state  TEXT NOT NULL CHECK (approval_state IN ('not_required','pending','approved','denied')),
    approval_reason TEXT NOT NULL DEFAULT '',
    status          TEXT NOT NULL CHECK (status IN ('issued','succeeded','failed','denied')),
    observation     TEXT NOT NULL DEFAULT '',
    created_at      TEXT NOT NULL,
    completed_at    TEXT
);
CREATE INDEX idx_agent_actions_task ON agent_actions(task_id, id);
