-- Schema version 1, see SCHEMA_VERSION in store.py. Times are unix seconds.

-- Uploaded firmware.bin files, one row per upload. Immutable: never UPDATEd.
CREATE TABLE firmwares (
    firmware_id INTEGER PRIMARY KEY,
    name        TEXT    NOT NULL CHECK (length(name) BETWEEN 1 AND 64),  -- 64 = FIRMWARE_NAME_MAX_LEN
    sha256      BLOB    NOT NULL CHECK (length(sha256) = 32),            -- of data, the raw upload
    size        INTEGER NOT NULL CHECK (size = length(data) AND size > 0),
    data        BLOB    NOT NULL,
    uploaded_at REAL    NOT NULL
);
CREATE INDEX firmwares_by_sha256 ON firmwares(sha256);

-- What each front unit is served now: at most one row per device.
CREATE TABLE assignments (
    device_id   INTEGER PRIMARY KEY CHECK (device_id BETWEEN 0 AND 65535),
    firmware_id INTEGER NOT NULL REFERENCES firmwares(firmware_id) ON DELETE RESTRICT,
    ver         INTEGER NOT NULL CHECK (ver BETWEEN 0 AND 4294967295),
    assigned_at REAL    NOT NULL
);

-- Latest known state of each front unit. No FK to assignments: either can exist without the other.
CREATE TABLE devices (
    device_id   INTEGER PRIMARY KEY CHECK (device_id BETWEEN 0 AND 65535),
    first_seen  REAL    NOT NULL,
    last_seen   REAL    NOT NULL,
    last_packet TEXT    NOT NULL,
    current_ver INTEGER CHECK (current_ver BETWEEN 0 AND 4294967295),  -- from VERSION_REQ
    last_status INTEGER                                                -- from UPDATE_COMPLETE, raw
);

-- Append-only history. Rows are never UPDATEd or DELETEd.
CREATE TABLE device_events (
    event_id    INTEGER PRIMARY KEY,
    device_id   INTEGER NOT NULL CHECK (device_id BETWEEN 0 AND 65535),
    at          REAL    NOT NULL,
    kind        TEXT    NOT NULL CHECK (kind IN ('VERSION', 'UPDATE_COMPLETE', 'ASSIGNED', 'UNASSIGNED')),
    ver         INTEGER,  -- reported (VERSION, UPDATE_COMPLETE) or assigned (ASSIGNED)
    status      INTEGER,  -- UPDATE_COMPLETE only
    firmware_id INTEGER REFERENCES firmwares(firmware_id) ON DELETE RESTRICT  -- assigned at that moment
);
CREATE INDEX device_events_by_device ON device_events(device_id, at);
