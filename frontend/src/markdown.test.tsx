import { afterEach, expect, it } from 'vitest';
import { cleanup, render } from '@testing-library/react';
import { Markdown } from './markdown';

afterEach(cleanup);

it('renders http(s) links as <a>, and javascript:/data: links as plain text', () => {
  const { container } = render(
    <Markdown text={'[ok](https://example.org) [x](javascript:alert(1)) [y](data:text/html,hi)'} />,
  );
  const links = [...container.querySelectorAll('a')];
  expect(links.map((a) => a.getAttribute('href'))).toEqual(['https://example.org']);
  expect(container.textContent).toContain('x');
  expect(container.textContent).toContain('y');
  expect(container.innerHTML).not.toMatch(/javascript:|data:text/);
});

it('nests indented list items under the item above, with their wrapped lines', () => {
  const { container } = render(
    <Markdown text={'- top one\n  - child a\n    wraps on\n  - child b\n- top two'} />,
  );
  const top = container.querySelectorAll(':scope > ul > li');
  expect(top.length).toBe(2);
  const kids = [...top[0].querySelectorAll(':scope > ul > li')].map((li) => li.textContent);
  expect(kids).toEqual(['child a wraps on', 'child b']);
  expect(top[1].textContent).toBe('top two');
});

it('renders code inside bold text', () => {
  const { container } = render(<Markdown text={'- **`fsync`**: slow'} />);
  expect(container.querySelector('strong > code')?.textContent).toBe('fsync');
  expect(container.textContent).toBe('fsync: slow');
});
