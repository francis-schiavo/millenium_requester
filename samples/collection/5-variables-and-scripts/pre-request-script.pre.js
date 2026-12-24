// Runs before the request is sent: adds a header and keeps a script-local value for the tests.
vars.set("request_id", crypto.randomUUID());
req.headers.set("X-Request-Id", vars.get("request_id"));
