// /status/{code} answers with any status from 100 to 599; tests can expect errors too.
test("answers 404 Not Found", () => {
  expect(res.status).toBe(404);
});
