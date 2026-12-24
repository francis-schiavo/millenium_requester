// OAuth 2.0 Client Credentials: Send fetches a token from the mock's /oauth/token by itself and
// sends it as a bearer token. The token line in the Auth tab shows when it expires.
test("sent with a fetched access token", () => {
  expect(res.status).toBe(200);
  expect(res.json().token.length).toBeGreaterThan(20);
});
