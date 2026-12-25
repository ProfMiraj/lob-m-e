import { useId, type InputHTMLAttributes, type SelectHTMLAttributes } from 'react';

// Labelled form fields as rows of a Panel. 15 digits are always exact in a JavaScript number.
export const INTEGER = { inputMode: 'numeric', pattern: '-?[0-9]{1,15}', title: 'A whole number' } as const;

export function Field({ label, ...input }: { label: string } & InputHTMLAttributes<HTMLInputElement>) {
  const id = useId();
  return (
    <tr>
      <td><label htmlFor={id}>{label}</label></td>
      <td><input id={id} autoComplete="off" required {...input} /></td>
    </tr>
  );
}

export function Choice({ label, options, ...select }: { label: string; options: string[] } & SelectHTMLAttributes<HTMLSelectElement>) {
  const id = useId();
  return (
    <tr>
      <td><label htmlFor={id}>{label}</label></td>
      <td><select id={id} {...select}>{options.map((o) => <option key={o}>{o}</option>)}</select></td>
    </tr>
  );
}
