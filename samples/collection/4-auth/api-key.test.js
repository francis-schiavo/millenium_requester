// API key: sent as the header X-API-Key (an API key can also go in the query).
test("the mock accepted the key", () => {
  expect(res.status).toBe(200);
  expect(res.json().authenticated).toBe(true);
});
