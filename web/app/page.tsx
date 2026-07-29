import type { Metadata } from "next";
import { ComputeTerminal } from "./terminal";

export const metadata: Metadata = {
  title: "Compute Market Terminal",
  description:
    "A real-time compute exchange research terminal for GPU inventory, jobs, matching, and market-making.",
};

export default function Home() {
  return <ComputeTerminal />;
}
