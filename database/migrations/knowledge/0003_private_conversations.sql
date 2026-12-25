-- A conversation that ever contained private content stays private: its history is part of later requests.
ALTER TABLE conversations ADD COLUMN private INTEGER NOT NULL DEFAULT 0;
