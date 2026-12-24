// Fetches the pet whose id "Create a pet" saved in pet_id. Hover {{pet_id}} in the URL to see its
// value and where it comes from.
test("it is the pet we created", () => {
  expect(res.status).toBe(200);
  expect(res.json().id).toBe(Number(env.get("pet_id")));
  expect(res.json().name).toBe("Rex");
});
