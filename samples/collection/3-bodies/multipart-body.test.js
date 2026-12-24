// A multipart/form-data body. A part may send a file instead of text, and may have its own
// content type.
test("the mock read both parts", () => {
  const echo = res.json();
  expect(echo.form.name).toBe("Rex");
  expect(echo.form.notes).toBe('{"likes": "walks"}');
  expect(echo.headers["content-type"]).toContain("multipart/form-data");
});
