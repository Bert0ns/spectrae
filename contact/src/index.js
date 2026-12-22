// The Worker's entry module. It may export handlers only, so everything else is in form.js.
import { handle } from "./form.js";

export default { fetch: handle };
