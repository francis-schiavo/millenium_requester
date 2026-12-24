// An application/x-www-form-urlencoded form, as an HTML form posts it.
test("the mock read the form fields", () => {
  const echo = res.json();
  expect(echo.form).toEqual({ name: "Rex", tag: "good dog" });
  expect(echo.headers["content-type"]).toContain("application/x-www-form-urlencoded");
});
