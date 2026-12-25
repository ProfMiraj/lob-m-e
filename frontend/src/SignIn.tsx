import { useRef, useSyncExternalStore, type FormEvent } from 'react';
import Panel from './Panel';
import { Act } from './form';
import { session } from './session';

// The login form, for each page that needs a login (T37). It is there only while a token can help: not when somebody is
// logged in, and not when the service is closed. The page then says why it has no data (`cause` in session.ts).
export default function SignIn() {
  const { person, closed, reason } = useSyncExternalStore(session.subscribe, session.getView);
  const field = useRef<HTMLInputElement>(null);
  if (person || closed) return null;

  const signIn = (e: FormEvent) => {
    e.preventDefault();
    const typed = field.current!.value.trim();
    field.current!.value = '';
    session.logIn(typed);
  };

  return (
    <form onSubmit={signIn}>
      <Panel title="Sign in" cols={['Field', 'Value']}>
        {/* No name: a form field without one never goes into a URL. */}
        <tr>
          <td><label htmlFor="token">Token</label></td>
          <td className="acts">
            <input id="token" ref={field} type="password" autoComplete="off" required
              pattern="\s*[A-Za-z0-9._~+\/=\-]+\s*" title="Only letters, digits and . _ ~ + / = -" />
            <Act type="submit">Use token</Act>
          </td>
        </tr>
        {reason && <tr><td colSpan={2} className="text warn"><span role="alert">{reason}</span></td></tr>}
        <tr><td colSpan={2} className="text stale">The token stays in the memory of this tab. It is gone after Log out and after a reload.</td></tr>
      </Panel>
    </form>
  );
}
