// With "Follow redirects" off (Options tab) you see the redirect itself.
test("answers 302 with a Location", () => {
  expect(res.status).toBe(302);
  expect(res.headers.get("Location")).toBe("/json");
});
