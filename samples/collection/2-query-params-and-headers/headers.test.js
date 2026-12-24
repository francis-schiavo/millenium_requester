// Request headers: a disabled row (unticked) is kept but not sent. The echo lists header names in
// lower case.
test("enabled headers are sent", () => {
  const headers = res.json().headers;
  expect(headers.accept).toBe("application/json");
  expect(headers["x-sample"]).toBe("hello");
});
test("a disabled header is not sent", () => {
  expect(res.json().headers["x-disabled"]).toBeUndefined();
});
test("the response has a Content-Type", () => {
  expect(res.headers.get("content-type")).toContain("json");
});
