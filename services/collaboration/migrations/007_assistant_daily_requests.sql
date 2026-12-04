CREATE TABLE assistant_daily_requests (
  scope text PRIMARY KEY,
  day date NOT NULL,
  request_count integer NOT NULL CHECK (request_count > 0)
);
