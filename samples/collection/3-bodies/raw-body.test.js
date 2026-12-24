// A raw body is sent byte for byte with the content type you choose.
test("the body arrived as typed", () => {
  const echo = res.json();
  expect(echo.body).toBe("Hello from Millenium Requester.\nRaw bodies are sent exactly as typed.\n");
  expect(echo.headers["content-type"]).toBe("text/plain");
});
