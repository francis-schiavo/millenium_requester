// OAuth 2.0 Authorization Code (PKCE): press Get New Access Token in the Auth tab first. Your
// browser opens the mock's /oauth/authorize, which approves at once and sends the browser back to
// the app; then Send uses the token.
test("sent with the token from the login", () => {
  expect(res.status).toBe(200);
  expect(res.json().token.length).toBeGreaterThan(20);
});
