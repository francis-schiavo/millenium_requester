// Basic auth: the Auth tab sends "Authorization: Basic ..." built from the user name and password.
// These are fake credentials for the mock server; for a real service put the password in a secret
// variable.
test("the mock accepted the credentials", () => {
  expect(res.status).toBe(200);
  expect(res.json()).toEqual({ authenticated: true, user: "mock-user" });
});
