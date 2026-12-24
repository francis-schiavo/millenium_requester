// The script in the Pre-request Script tab set the X-Request-Id header; vars values live until
// the tests of the same send have run.
test("the header from the script was sent", () => {
  expect(res.json().headers["x-request-id"]).toBe(vars.get("request_id"));
});
test("the response came back quickly", () => {
  expect(res.time).toBeLessThan(5000);
});
