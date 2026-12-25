import { problem, request, type Answer, type Options } from './api';

// The login of the pages (T37). Contract: docs/ops-api.md. It lives outside the pages, like the feed, so it stays when
// the page changes. The token is only here, in the memory of this tab: not in the view that the pages get, and never in
// the storage of the browser. A log out, a 401 or a reload ends it.
type Person = { actor: string; account: number | null }; // null: this person has no account
type View = {
  person?: Person; // undefined: nobody is logged in. Each login gives a new object, so a page can tell two logins apart
  closed: boolean; // no token is configured at the service, so nobody can log in
  cause: string; // why nobody is logged in, for a panel without data
  reason: string; // why a token was not taken, or why the login ended
};

const notConfigured = (answer?: Answer) => answer?.body?.error === 'auth_not_configured';

class Session {
  private listeners = new Set<() => void>();
  private token = '';
  private question?: object; // the newest one that has no answer yet
  private view: View = { closed: false, cause: problem(), reason: '' };

  // For useSyncExternalStore. If nobody is logged in when a page opens, it asks if the service is open.
  subscribe = (listener: () => void) => {
    this.listeners.add(listener);
    if (this.listeners.size === 1 && !this.token) this.logIn();
    return () => { this.listeners.delete(listener); };
  };
  getView = () => this.view;

  // Asks who has the token, and keeps it only if the service gives a name. Without a token it learns only if the
  // service is open, so it does not stop a login that is on its way.
  logIn = async (token = '') => {
    if (!token && this.question) return;
    const question = (this.question = {});
    this.set({ ...this.view, reason: '' });
    const answer = await request('GET', '/ops-api/me', { token });
    if (question !== this.question) return; // too late: another login came first
    this.question = undefined;
    const { actor, account } = answer.body ?? {};
    if (token && answer.status === 200 && typeof actor === 'string' && (account === null || typeof account === 'number')) {
      this.token = token;
      this.set({ person: { actor, account }, closed: false, cause: '', reason: '' });
    } else this.end(answer, token && problem(answer));
  };

  logOut = () => this.end();

  // Sends a request with the token. A refusal of the token ends the login, but only the login that sent it: a late
  // answer never logs out the next person.
  request = async (method: string, path: string, options?: Omit<Options, 'token'>) => {
    const { token } = this;
    const answer = await request(method, path, { ...options, token });
    if (token === this.token && (answer.status === 401 || notConfigured(answer))) this.end(answer, problem(answer));
    return answer;
  };

  private end(answer?: Answer, reason = '') {
    this.token = '';
    const cause = !answer || answer.status === 401 ? 'ENTER YOUR TOKEN' : problem(answer);
    this.set({ closed: notConfigured(answer), cause, reason });
  }

  private set(view: View) {
    this.view = view;
    this.listeners.forEach((listener) => listener());
  }
}

export const session = new Session();
