// DELETE /anything/42: the echo shows the method and the path.
test("the mock saw a DELETE of /anything/42", () => {
  const echo = res.json();
  expect(echo.method).toBe("DELETE");
  expect(echo.url).toMatch(/\/anything\/42$/);
});
