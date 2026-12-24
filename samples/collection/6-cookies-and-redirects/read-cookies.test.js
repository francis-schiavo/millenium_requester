// The cookie jar sends the cookie that "Set a cookie" received.
test("the cookie is sent", () => {
  expect(res.json().cookies).toEqual({ flavour: "chocolate" });
});
