// Three redirects in a row, then /anything. Redirects are followed unless the Options tab says
// otherwise.
test("ended on /anything", () => {
  expect(res.status).toBe(200);
  expect(res.json().url).toMatch(/\/anything$/);
});
