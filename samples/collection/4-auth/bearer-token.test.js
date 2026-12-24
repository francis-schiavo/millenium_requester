// Bearer token: sends "Authorization: Bearer <token>". The mock accepts any token.
test("the mock saw the token", () => {
  expect(res.status).toBe(200);
  expect(res.json().token).toBe("mock-token");
});
