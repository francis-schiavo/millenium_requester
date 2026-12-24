// GET a fixed JSON document. Send it, then look at the Test Results tab of the response.
test("answers 200 OK", () => {
  expect(res.status).toBe(200);
});
test("is JSON", () => {
  expect(res.headers.get("Content-Type")).toContain("application/json");
  expect(res.json().slideshow.slides).toHaveLength(2);
});
